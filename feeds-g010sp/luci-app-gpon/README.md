# luci-app-gpon (Nokia G-010S-P)

Custom 5-tab English LuCI application (`view/gpon/*.js` + `rpcd/ucode/luci.gpon` + `/usr/sbin/gpon-status`) for the **Nokia G-010S-P** GPON SFP ONT running OpenWrt `25.12.6` / Linux `6.12`.

## Views (`GPON` menu)

| Tab | View | Purpose |
|---|---|---|
| Status | `view/gpon/status.js` | PLOAM `O0..O7`, ONU ID, RX optical power (`dBm`/`mW`), die & BOSA temperature, `tx_lockout`, zero-gated `bias_ma` + `bias_lut_ma`, VAPD voltage, SGMII carrier, and PE firmware version. |
| Identity | `view/gpon/identity.js` | UCI `gpon.identity` editor (`serial`, `vendor_id`, `equipment_id`, `omcid_version`, `ont_version`, masked PLOAM password, factory vs override display). |
| SFP & DDM | `view/gpon/sfp.js` | Live SFF-8472 `0x50` (`A0h`) identity fields + `0x51` (`A2h`) DDM telemetry and hex dumps. |
| PON & Optics | `view/gpon/pon.js` | `omcid-libre` (`line_enable`, `gpe_apply`, `mib_profile`, `swdl_policy`), `gpon_optic` (`tx_lockout`, `tables`, `goi_init`), and `gpon_lan` (`1000`/`2500` HSGMII) controls. |
| Diagnostics | `view/gpon/diagnostics.js` | Live cards for `omcid-libre`, `gpon-monit` health/faults, `gpon-igmp` hardware multicast snooping, `/proc/driver/onu/synce`, `dmesg`, and `gpon_pe_status`. |

## Ubus Methods (`luci.gpon`)

- `status`, `identity`, `sfp`, `pon`, `diagnostics` (all read-only via `rpcd` ucode backend; writes use standard OpenWrt UCI RPC with rollback).

## Host Tests

```sh
sh tests/run.sh
```
Runs `gpon-status` ASan/UBSan tests, ACL checks, JS syntax validation, mock ucode backend tests across all 5 tabs, and XSS checks ensuring no unescaped dynamic string reaches innerHTML.
