// XSS guard: luci.js assigns a bare string child to innerHTML, an array of
// strings to text nodes. Run all 5 views with hostile backend data under an E()
// stub that throws on any non-array, non-node child.
var fs = require('fs'), dir = process.argv[2];
var EVIL = '<img src=x onerror=alert(1)>';
function mk(tag, attrs, kids) { return { tag: tag, attrs: attrs, kids: kids, addEventListener: function() {} }; }
function E(tag, a, b) {
	var attrs = a, kids = b;
	if (Array.isArray(a) || typeof a === 'string' || (a && a.tag && !('class' in a) && b === undefined)) { attrs = {}; kids = a; }
	if (kids === undefined) kids = [];
	if (!Array.isArray(kids)) {
		if (kids && typeof kids === 'object') kids = [kids];
		else throw new Error('bare child (innerHTML sink) in <' + tag + '>: ' + String(kids).slice(0, 60));
	}
	return mk(tag, attrs, kids.slice());
}
function load(relPath) {
	var path = relPath.indexOf('/') >= 0 ? (dir + '/' + relPath) : (dir + '/' + relPath + '.js');
	var src = fs.readFileSync(path, 'utf8');
	var view = { extend: function(o) { return o; } };
	var baseclass = { extend: function(o) { return o; } };
	var stubs = { dom: { content: function() {} }, poll: { add: function() {} },
		rpc: { declare: function() { return function() { return Promise.resolve({}); }; } },
		view: view, baseclass: baseclass,
		uci: { load: function() { return Promise.resolve(); }, get: function() {}, set: function() {}, unset: function() {}, save: function() { return Promise.resolve(); } },
		ui: { addNotification: function() {}, createHandlerFn: function(t, f) { return f; } },
		form: {} };
	var names = Object.keys(stubs);
	var fn = new Function('E', '_', 'L', 'document', 'window', 'confirm', names.join(','), src);
	return fn.apply(null, [E, function(s) { return { format: function() { return s; }, toString: function() { return s; }, valueOf: function() { return s; } }; }, { resolveDefault: function(p) { return p; } }, {}, {}, null]
		.concat(names.map(function(n) { return stubs[n]; })));
}
function walk(n, out) { if (n == null) return; if (typeof n === 'string') { out.push(n); return; }
	(n.kids || []).forEach(function(k) { walk(k, out); }); }
function check(name, v, data) {
	var out = []; var tree = v.render(data); walk(tree, out);
	if (!out.some(function(s) { return s.indexOf(EVIL) >= 0; })) throw new Error(name + ': hostile data not rendered as text');
	console.log(name + ' ok (' + out.length + ' text nodes)');
}
function checkInputs(name, v, data) {
	var vals = []; var tree = v.render(data);
	(function w(n) { if (n == null || typeof n === 'string') return;
		if (n.attrs && typeof n.attrs.value === 'string') vals.push(n.attrs.value);
		(n.kids || []).forEach(w); })(tree);
	if (!vals.some(function(s) { return s.indexOf(EVIL) >= 0; })) throw new Error(name + ': values did not reach inputs');
	console.log(name + ' ok (' + vals.length + ' inputs with value)');
}

check('05_gpon', load('../status/include/05_gpon.js'), { error: EVIL, ploam: 'O5', onu_id: 1, rx_mw: 1, tx_mw: 1.1, onu_dev: true, optic_dev: true,
	system_info: { model: 'Nokia G-010S-P', release: 'OpenWrt 25.12.6', target: 'lantiq/falcon', kernel: '6.12.112', hostname: 'OpenWrt' },
	omcid: { omcid: 'running', mib_profile: 'veip', upload_done: true, me_count: 169, swdl_policy: 'stage_ack', swdl_remote: '192.168.250.1:8765', swdl_count: 1, swdl_last_bytes: 4096, swdl_last_crc_ok: true, lct_capture_state: 'applied', olt_vendor: 'HWTC' },
	pe_fw_version: '9.90.6.1', gpe_hw: { num_pe: 6, ssb_size: 18432, dbru_mode: 1, aging_time: 300, max_frame_size: 2000, gem_blk_len: 48, gem_payload_max: 4095, pdu_max_eth: 2047, pdu_max_omci: 1984, pdu_max_ip: 65535, fsqm_llt_max: 18432, fsqm_free: 18000, fsqm_irnicr: 0, gpearb_cntr: 63 },
	microcode_parity: { ext_vlan_inc: 1, queue_marking_mode: 3, exception_profile: 3, base_queue_index: 152, per_vlan_meter: 1, dot1_xstate: 1, ds_gems: 3, us_gems: 3, tagg_filters: 2 },
	bosa_hw: { ith_ma: 8.5, se_uw_ma: 95.2, rx_overload: false, bias_overload: false, mod_overload: false, laser_overload: false, rogue_p0: false, rogue_p1: false, tia_gain_ref: 2, tia_gain_global: 3, mpd_cal_ref: 3, mpd_cal_global: 2, p0_dref: 101.0, p1_dref: 1202.0, p0_dcal: 2484.0, p1_dcal: 2484.0 },
	driver_health: { omci_ds: 414, omci_ds_drop: 0, omci_us: 414, nfc_fifo_avail: 0, nfc_fifo_lost: 0, max_ioctl_ms: 10, optic_fifo_avail: 0, optic_fifo_lost: 0, bp0iba: 0, bp0ba: 0, sigdet: 0, los_irq: 0 },
	bridge_ports: [{ idx: 0, tp_type: 11, tp_ptr: 0, learning_en: 1, tag_f_eg: 0, tag_f_in: 0, eg_untag_drop: 0, in_untag_drop: 0, ibp_good: 10, ibp_discard: 0, ebp_good: 10, ebp_discard: 0, learning_discard: 0 }],
	sfp_a0: { vendor_name: EVIL, vendor_oui: '00:00:00', vendor_partno: EVIL, serial_no: EVIL },
	sfp_ddm: { temp_c: 40, vcc_v: 3.3, bias_ma: 0, tx_mw: 0, rx_mw: 0, alarm_flags: '0x0000', warning_flags: '0x0000' } });
check('identity', load('identity'), { error: EVIL, effective: { serial: EVIL, source: { serial: 'uci' }, ignored: [EVIL] },
	factory: { serial: EVIL, vendor_id: EVIL }, overrides: { serial: EVIL, vendor_id: EVIL, ploam_password: '********' } });
checkInputs('sfp', load('sfp'), { config: { vendor_name: EVIL, addr_eeprom_0: '0x50' }, a0: { vendor_name: EVIL, hex: [EVIL] } });
checkInputs('pon', load('pon'), { tx_lockout: true, cal_present: true, omcid: { lct_uni: EVIL, swdl_remote: EVIL }, optic_tables: [{ name: EVIL, size: 1 }] });
check('diagnostics', load('diagnostics'), { omcid: { k: EVIL }, optic_status: EVIL, log: [EVIL] });

// Verify 05_gpon.js accepts real browser DOM nodes (nodeType: 1, no .tag) without String(node) -> "[object ...]" and handles empty/null data
(function checkRealDomNodes() {
	var src = fs.readFileSync(dir + '/../status/include/05_gpon.js', 'utf8');
	var baseclass = { extend: function(o) { return o; } };
	function DomE(tag, a, b) {
		var attrs = a, kids = b;
		if (Array.isArray(a) || typeof a === 'string' || (a && a.nodeType === 1 && b === undefined)) { attrs = {}; kids = a; }
		if (kids === undefined) kids = [];
		if (!Array.isArray(kids)) kids = [kids];
		return { nodeType: 1, tagName: String(tag).toUpperCase(), attrs: attrs, kids: kids.slice(),
			addEventListener: function() {}, toString: function() { return '[object HTMLSpanElement]'; } };
	}
	var stubs = { rpc: { declare: function() { return function() { return Promise.resolve({}); }; } }, baseclass: baseclass };
	var names = Object.keys(stubs);
	var fn = new Function('E', '_', 'L', 'document', 'window', 'confirm', names.join(','), src);
	var v = fn.apply(null, [DomE, function(s) { return { format: function() { return s; }, toString: function() { return s; }, valueOf: function() { return s; } }; }, { resolveDefault: function(p) { return p; } }, {}, {}, null]
		.concat(names.map(function(n) { return stubs[n]; })));
	var out = [];
	var tree = v.render({ ploam: 'O5', onu_id: 9, rx_mw: 0.015, tx_mw: 1.04, tx_lockout: false, sgmii_carrier: true,
		onu_dev: true, optic_dev: true, lan: { link: '2500M', duplex: 'Full', mode: 'SGMII 2.5G (HSGMII)', port: 3 },
		monit: { health: 'ok', polls: 10, faults: [] }, igmp: { enabled: true, active_groups: 0, joins_total: 0 } });
	walk(tree, out);
	if (out.some(function(s) { return s.indexOf('[object ') >= 0; }))
		throw new Error('05_gpon DOM check: serialized DOM node to [object ...]');
	if (out.length <= 40)
		throw new Error('05_gpon DOM check: rendered tree unexpectedly small (' + out.length + ' text nodes)');
	var outArr = [];
	var treeArr = v.render([
		{ error: EVIL, ploam: 'O5', onu_id: 9, rx_mw: 0.015, tx_mw: 1.04, tx_lockout: false, sgmii_carrier: true,
			onu_dev: true, optic_dev: true, lct0_ip: '192.168.250.2/24', lct0_mac: '02:00:00:00:00:02', vlans: [100, 660],
			lan: { link: '2500M', duplex: 'Full', mode: 'SGMII 2.5G (HSGMII)', port: 3, rx_frames: 10, tx_frames: 20, rx_bytes: 1000, tx_bytes: 2000 },
			host_overview: { conntrack_count: 12, conntrack_max: 7168, lan_gw: EVIL, lan_dns: '192.168.250.1', dhcp_ignore: false,
				dhcp_leases_count: 1, dhcp_leases: [{ mac: 'aa:bb:cc:dd:ee:ff', ip: '192.168.1.99', host: EVIL }] } },
		{ uptime: 120, load: [655, 1310, 1966], memory: { total: 56578048, available: 21348352, cached: 15454208, buffered: 0 },
			root: { total: 9728, used: 504, avail: 9224 }, tmp: { total: 27624, used: 236, avail: 27388 } },
		{ hostname: EVIL, system: EVIL, model: EVIL, kernel: '6.12.112', release: { description: 'OpenWrt 25.12.6' } }
	]);
	walk(treeArr, outArr);
	if (outArr.some(function(s) { return s.indexOf('[object ') >= 0; }))
		throw new Error('05_gpon array DOM check: serialized DOM node to [object ...]');
	if (!outArr.some(function(s) { return s.indexOf(EVIL) >= 0; }) || outArr.length <= 40)
		throw new Error('05_gpon array DOM check: unexpected text nodes (' + outArr.length + ')');
	v.render({});
	v.render(null);
	console.log('05_gpon dom-node & empty/null ok (' + out.length + ' / ' + outArr.length + ' text nodes)');
})();

// Regression guards for 05_gpon.js: (1) _prevPoll delta across consecutive renders, (2) no ES2018 lookbehind, (3) sensor search filters
(function checkOverviewRegressions() {
	var src = fs.readFileSync(dir + '/../status/include/05_gpon.js', 'utf8');
	if (/\(\?</.test(src))
		throw new Error('05_gpon.js contains ES2018 lookbehind regex');
	if (src.indexOf('gpon-srow') < 0 || !/gpon-srow.*data-filter/.test(src))
		throw new Error('05_gpon.js sensor rows missing data-filter attribute');
	var baseclass = { extend: function(o) { return o; } };
	function DomE(tag, a, b) {
		var attrs = a, kids = b;
		if (Array.isArray(a) || typeof a === 'string' || (a && a.nodeType === 1 && b === undefined)) { attrs = {}; kids = a; }
		if (kids === undefined) kids = [];
		if (!Array.isArray(kids)) kids = [kids];
		return { nodeType: 1, tagName: String(tag).toUpperCase(), attrs: attrs, kids: kids.slice(),
			addEventListener: function() {}, toString: function() { return '[object HTMLSpanElement]'; } };
	}
	var fn = new Function('E', '_', 'L', 'document', 'window', 'confirm', 'rpc', 'baseclass', src);
	var v = fn(DomE, function(s) { return { format: function() { return s; }, toString: function() { return s; }, valueOf: function() { return s; } }; },
		{ resolveDefault: function(p) { return p; } }, {}, {}, null,
		{ declare: function() { return function() { return Promise.resolve({}); }; } }, baseclass);
	v.render({ timestamp_ms: 1000, onu_dev: true, optic_dev: true, ploam: 'O5', gtc: { bip_errors: 10 } });
	var t2 = v.render({ timestamp_ms: 6000, onu_dev: true, optic_dev: true, ploam: 'O5', gtc: { bip_errors: 15 } });
	var out2 = [];
	walk(t2, out2);
	if (out2.indexOf('+5') < 0)
		throw new Error('05_gpon.js _prevPoll regression: expected +5 delta on second poll, got none');
	console.log('05_gpon regression guards ok (+5 delta, no lookbehind, sensor filter)');
})();
