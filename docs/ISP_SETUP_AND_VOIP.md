# Dual-VLAN ISP GPON + IMS VoIP Router Setup & Capture Guide

This guide documents a production-verified multi-VLAN FTTH setup combining a **Nokia G-010S-P** SFP ONT (`OpenWrt 25.12.6`, `2.5G HSGMII`) with an upstream router (**VyOS**, **OpenWrt**, or **pfSense**) carrying **PPPoE Internet (IPv4 + IPv6 PD)**, **SIP/IMS VoIP on a dedicated 802.1p-tagged VLAN**, untagged **ONT management (`192.168.250.0/24`)**, and **off-device OLT SWDL/OMCI capture**.

> **Sanitized Reference Note:** Replace all `<PLACEHOLDER>` values below with parameters provisioned by your own ISP / ONT configuration.

---

## 1. Dual-VLAN Topology Pattern (Bridge-Only Stick)

```text
ISP OLT (GPON Fiber)
   │
   ▼  (SC/APC wall -> SC/UPC SFP via hybrid patch cord if your stick is UPC)
[Nokia G-010S-P — OpenWrt 25.12.6, mib_profile='veip', 2500M HSGMII]
   │  SFP Mgmt IP: 192.168.250.2/24 (untagged lct0, LCT capture='mgmt')
   ▼
[2.5G SFP Media Converter / SFP+ Cage]
   │
   ▼
[Upstream Router Parent NIC (e.g. VyOS eth2 or OpenWrt br-wan)]
   ├─ <parent>          192.168.250.1/24          -> Direct NATted LAN access to ONT LuCI/SSH + SWDL capture (:8765)
   ├─ <parent>.<WAN_VID>  PPPoE (802.1p 0)        -> Public IPv4 + IPv6 IA_NA/IA_PD (/64) + optional TR-069
   └─ <parent>.<VOIP_VID> Static / DHCP (PCP=7)   -> Isolated ISP IMS/VoIP network + explicit 1:1 UDP NAT
```

Example VLAN layout observed on production dual-play Huawei (`HWTC`) OLTs:
- **Internet VLAN (e.g. `100`, 802.1p `0`):** PPPoE client (MTU `1492`, MSS clamp `1452`), IPv6 DHCPv6-PD (`reqprefix=64`), optional TR-069 riding on WAN.
- **VoIP / IMS VLAN (e.g. `660`, 802.1p `7` mandatory):** Static or DHCP IPv4 (`<VOIP_STATIC_IP>/<PREFIX>`), gateway `<VOIP_GATEWAY>`, isolated firewall zone (`voip`), routes to `<VOIP_MEDIA_SUBNET>` (`10.0.0.0/8`) and `<IMS_PROXY_PRIMARY>` via `<VOIP_GATEWAY>`.

---

## 2. Seven Proven GPON + IMS VoIP Pitfalls & Fixes

1. **huawei `HWTC` OLTs Require `mib_profile='veip'` (`ME 329`) for Multi-Service VLANs:**
   - Under `pptp` (`ME 11`), Huawei OLTs often push a bridged-LAN `ME 171` Extended VLAN rule set mapping the Internet VLAN plus a catch-all 1-tag `DISCARD` rule, which silently drops the VoIP VLAN.
   - **Fix:** Use `omcid.main.mib_profile='veip'` (`uci set omcid.main.mib_profile='veip'`) so `omcid-libre` exposes a transparent VEIP `ME 329` UNI and receives clean `ME 171` + GEM flows for both Internet and VoIP with zero `omci rc=` rejections.
2. **Disable SIP ALG (`nf_nat_sip` / `nf_conntrack_sip` / `siproxd`):**
   - When the SIP client advertises the router's VoIP VLAN IP (`publicAddr=<VOIP_STATIC_IP>`), Linux `nf_nat_sip` rewrites `Via`/`Contact` replies back to the LAN IP and enforces `sip_direct_signalling=1` / `sip_direct_media=1`, causing `504 Server Time-out` or one-way/no RTP audio when media gateways sit on separate IPs from the SIP proxy.
   - **Fix:** Completely remove/disable SIP ALG helpers and use explicit 1:1 UDP port forwarding (`5060` + pinned RTP range `4000-4050`).
3. **Separate IMS Proxy vs. Media Gateway Subnets:**
   - Outbound SIP signaling may talk to `<IMS_PROXY_PRIMARY>:5060` while RTP media arrives from separate regional media gateway IPs inside `10.0.0.0/8`.
   - **Fix:** Route the full media subnet (`10.0.0.0/8`) via `<VOIP_GATEWAY>` on the VoIP VLAN interface and never restrict inbound RTP DNAT source IPs to a single proxy IP.
4. **Enforce 802.1p PCP `7` on Egress VoIP Frames:**
   - Carrier OLTs frequently drop priority-0 SIP/RTP packets on the VoIP VLAN.
   - **Fix:** Map all SKB priorities `0..7` to PCP `7` (`0:7 1:7 2:7 3:7 4:7 5:7 6:7 7:7`) on the VoIP VLAN sub-interface.
5. **Allow Fragmented UDP SIP Packets (`> 1500 B`):**
   - Incoming IMS `INVITE` / `NOTIFY` messages commonly exceed `1500` bytes and arrive as fragmented IPv4 UDP packets. Ensure custom firewall/scrub rules allow IPv4 fragments on the VoIP zone (`nf_conntrack` and pfSense `scrub` reassemble them cleanly).
6. **OpenWrt PPPoE IPv6 `wan_6` Collision (`ubus error` loop):**
   - On OpenWrt routers (`25.12.x`), configuring `network.wan.ipv6='auto'` alongside an explicit `network.wan6` (`@wan`) spawns a colliding virtual `wan_6` interface that logs `ubus error: Invalid argument` continuously.
   - **Fix:** Set `network.wan.ipv6='1'` when using an explicit `network.wan6` DHCPv6-PD interface.
7. **Carrier DigitMap Prefix Rules:**
   - IMS gateways expecting `0<10-digit>` domestic dialing reject E.164 `+<country_code>...` calls with reorder tone / `487`. Configure softphone/ATA dialing plans accordingly.

---

## 3. Router Implementation Recipes (Sanitized)

### A. VyOS (`1.4` / `1.5` / `2026.x`)

```vyos
# 1. Untagged ONT management subnet + Internet VLAN + VoIP VLAN (PCP=7)
set interfaces ethernet eth2 description 'GPON-ONT-Trunk'
set interfaces ethernet eth2 address '192.168.250.1/24'

set interfaces ethernet eth2 vif <WAN_VID> description 'ISP-PPPoE'
set interfaces pppoe pppoe0 source-interface 'eth2.<WAN_VID>'
set interfaces pppoe pppoe0 authentication username '<PPPOE_USER>'
set interfaces pppoe pppoe0 authentication password '<PPPOE_PASSWORD>'
set interfaces pppoe pppoe0 mtu '1492'
set interfaces pppoe pppoe0 ipv6 address autoconf
set interfaces pppoe pppoe0 dhcpv6-options pd 0 length '64'
set interfaces pppoe pppoe0 dhcpv6-options pd 0 interface eth6 sla-id '0'

set interfaces ethernet eth2 vif <VOIP_VID> description 'ISP-VoIP'
set interfaces ethernet eth2 vif <VOIP_VID> address '<VOIP_STATIC_IP>/<PREFIX>'
set interfaces ethernet eth2 vif <VOIP_VID> egress-qos '0:7 1:7 2:7 3:7 4:7 5:7 6:7 7:7'

# 2. Static routes & local IMS hostname override
set protocols static route 10.0.0.0/8 next-hop <VOIP_GATEWAY>
set protocols static route <IMS_PROXY_PRIMARY>/32 next-hop <VOIP_GATEWAY>
set system static-host-mapping host-name <IMS_DOMAIN> inet <IMS_PROXY_PRIMARY>

# 3. Explicitly disable SIP ALG
delete system conntrack modules sip

# 4. LAN -> ONT management NAT + VoIP 1:1 NAT (UDP 5060 + 4000-4050 -> <LAN_SIP_HOST>)
set nat source rule 20 outbound-interface name 'pppoe0'
set nat source rule 20 source address '192.168.1.0/24'
set nat source rule 20 translation address 'masquerade'

set nat source rule 21 outbound-interface name 'eth2.<VOIP_VID>'
set nat source rule 21 source address '192.168.1.0/24'
set nat source rule 21 translation address 'masquerade'

set nat source rule 22 description 'LAN -> ONT Mgmt (lct0)'
set nat source rule 22 outbound-interface name 'eth2'
set nat source rule 22 source address '192.168.1.0/24'
set nat source rule 22 translation address 'masquerade'

set nat destination rule 21 inbound-interface name 'eth2.<VOIP_VID>'
set nat destination rule 21 protocol 'udp'
set nat destination rule 21 destination port '5060'
set nat destination rule 21 translation address '<LAN_SIP_HOST>'
set nat destination rule 21 translation port '5060'

set nat destination rule 22 inbound-interface name 'eth2.<VOIP_VID>'
set nat destination rule 22 protocol 'udp'
set nat destination rule 22 destination port '4000-4050'
set nat destination rule 22 translation address '<LAN_SIP_HOST>'
set nat destination rule 22 translation port '4000-4050'
```

### B. OpenWrt (`25.12.x` / `fw4`)

```sh
# VLAN 100 (WAN) & VLAN <VOIP_VID> (VoIP PCP=7)
uci set network.wan_vlan=device
uci set network.wan_vlan.type='8021q'
uci set network.wan_vlan.ifname='br-wan'
uci set network.wan_vlan.vid='<WAN_VID>'
uci set network.wan_vlan.name='br-wan.<WAN_VID>'

uci set network.voip_vlan=device
uci set network.voip_vlan.type='8021q'
uci set network.voip_vlan.ifname='br-wan'
uci set network.voip_vlan.vid='<VOIP_VID>'
uci set network.voip_vlan.name='br-wan.<VOIP_VID>'
for p in 0:7 1:7 2:7 3:7 4:7 5:7 6:7 7:7; do
  uci add_list network.voip_vlan.egress_qos_mapping="$p"
done

# PPPoE + IPv6 PD (ipv6='1' avoids duplicate wan_6)
uci set network.wan=interface
uci set network.wan.device='br-wan.<WAN_VID>'
uci set network.wan.proto='pppoe'
uci set network.wan.username='<PPPOE_USER>'
uci set network.wan.password='<PPPOE_PASSWORD>'
uci set network.wan.ipv6='1'
uci set network.wan.mtu='1492'

uci set network.wan6=interface
uci set network.wan6.device='@wan'
uci set network.wan6.proto='dhcpv6'
uci set network.wan6.reqaddress='try'
uci set network.wan6.reqprefix='64'

# Untagged ONT Management Interface (zero WAN-to-LAN bridge needed)
uci set network.wan_mgmt=interface
uci set network.wan_mgmt.device='br-wan'
uci set network.wan_mgmt.proto='static'
uci set network.wan_mgmt.ipaddr='192.168.250.1'
uci set network.wan_mgmt.netmask='255.255.255.0'
# Add 'wan_mgmt' and 'wan' to firewall wan zone (masq='1')

# VoIP Static Interface & Route (isolate into dedicated 'voip' fw4 zone, masq='1')
uci set network.voip=interface
uci set network.voip.device='br-wan.<VOIP_VID>'
uci set network.voip.proto='static'
uci set network.voip.ipaddr='<VOIP_STATIC_IP>'
uci set network.voip.netmask='<VOIP_NETMASK>'
uci set network.voip.defaultroute='0'
uci set network.voip.peerdns='0'

uci set network.voip_media=route
uci set network.voip_media.interface='voip'
uci set network.voip_media.target='10.0.0.0/8'
uci set network.voip_media.gateway='<VOIP_GATEWAY>'

uci set dhcp.@dnsmasq[0].address="/<IMS_DOMAIN>/<IMS_PROXY_PRIMARY>"
uci commit
```

### C. pfSense (`2.7+` / FreeBSD `pf`)
- **Critical Requirement:** pfSense Outbound NAT randomizes UDP source ports by default. You **must** switch **Firewall → NAT → Outbound** to *Hybrid Outbound NAT* and enable **Static Port** on the LAN → `VOIP` rule; otherwise `publicAddr=<VOIP_STATIC_IP>:5060` registration fails or drops inbound calls.
- Assign the parent NIC (`<NIC>`) as `ONT_MGMT` (`192.168.250.1/24`) with an Outbound NAT rule from LAN → `ONT_MGMT` for direct LuCI/SSH access to `192.168.250.2`, add VLAN `<VOIP_VID>` with PCP **`7`**, route `10.0.0.0/8` via `GW_VOIP`, and add 1:1 Port Forwards for UDP `5060` + `4000-4050` → `<LAN_SIP_HOST>`.

### D. SIP Client Settings (MicroSIP / ATA / PBX)
- **SIP Server / Public Address:** `<VOIP_STATIC_IP>` (with `sourcePort=5060`, `rtpPortMin=4000`, `rtpPortMax=4050`, STUN/ICE **disabled**)
- **Outbound Proxy:** `<IMS_PROXY_PRIMARY>`
- **Domain:** `<IMS_DOMAIN>`
- **Username / Login:** `<SIP_ACCOUNT>@<IMS_DOMAIN>`

---

## 4. Cloned ONT Identity & Off-Device SWDL / OMCI Capture Setup

Configure ONT identity and `veip` profile on the Nokia G-010S-P:
```sh
uci set gpon.identity.serial='<CLONED_GPON_SERIAL>'
uci set gpon.identity.vendor_id='<VENDOR_ID>'
uci set gpon.identity.equipment_id='<EQUIPMENT_ID>'
uci set gpon.identity.hw_version='<HW_VER>'
uci set gpon.identity.sw_version0='<SW_VER>'
uci set gpon.identity.sw_version1='<SW_VER>'
uci set omcid.main.mib_profile='veip'
uci set omcid.main.lct_capture='mgmt'
uci commit
```

To stream any OLT `ME 7` firmware push and real-time OMCI config mutations off-device to your upstream router (with **zero flash writes** and **zero `/tmp` RAM staging** on the stick), deploy [`scripts/isp-capture/`](../../scripts/isp-capture/README.md) on `192.168.250.1:8765` and enable on the stick:
```sh
uci set omcid.main.swdl_policy='stage_ack'
uci set omcid.main.swdl_remote='192.168.250.1:8765'
uci commit omcid
/etc/init.d/omcid restart
```

Zero-touch IPv6 link-local SSH tunnel fallback (no IP changes needed on the stick):
```sh
ssh -L 8080:[fe80::<ONT_IID>%<ROUTER_WAN_IF>]:80 root@<ROUTER_IP>
```
