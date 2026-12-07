// Test mock for the ucode 'uci' module.
let data = { voice: { mode: 'nat', device: 'host', vlan: '111', pcp: '5', freepbx_ip: '192.168.2.20', outbound_domain: 'ims.example.net', pcscf_alias: ['a.example.net'], lct_ip: '192.168.1.10', lct_gateway: '192.168.1.1',
	pcscf: '', rtp_low: '7070', rtp_high: '7089',
	return_route: ['192.168.2.0/25', '192.168.5.0/25'] },
	identity: { serial: 'ZZZZ00000001', ploam_password: 'topsecret01', registration_id: '', mac_lct: '02:00:00:00:00:10' } };
export function cursor() {
	return {
		get_first: (c, t) => 'settings',
		get_all: (c, s) => (c == 'gpon' ? data.identity : (c == 'omcid' ? { line_enable: '1', voice_bp: '0' } : data.voice)),
		unload: () => null
	};
};
