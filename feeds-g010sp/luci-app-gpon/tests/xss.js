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
	return mk(tag, attrs, kids);
}
function load(name) {
	var src = fs.readFileSync(dir + '/' + name + '.js', 'utf8');
	var view = { extend: function(o) { return o; } };
	var stubs = { dom: { content: function() {} }, poll: { add: function() {} },
		rpc: { declare: function() { return function() { return Promise.resolve({}); }; } },
		view: view, uci: { load: function() { return Promise.resolve(); }, get: function() {}, set: function() {}, unset: function() {}, save: function() { return Promise.resolve(); } },
		ui: { addNotification: function() {}, createHandlerFn: function(t, f) { return f; } },
		form: {} };
	var names = Object.keys(stubs);
	var fn = new Function('E', '_', 'L', 'document', 'window', 'confirm', names.join(','), src);
	return fn.apply(null, [E, function(s) { return { format: function() { return s; }, toString: function() { return s; }, valueOf: function() { return s; } }; }, {}, {}, {}, null]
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

check('status', load('status'), { error: EVIL, ploam: 'O5', onu_id: 1, rx_mw: 1, onu_dev: true, optic_dev: true,
	sfp_a0: { vendor_name: EVIL, vendor_oui: '00:00:00', vendor_partno: EVIL, serial_no: EVIL },
	sfp_ddm: { temp_c: 40, vcc_v: 3.3, bias_ma: 0, tx_mw: 0, rx_mw: 0 } });
check('identity', load('identity'), { error: EVIL, effective: { serial: EVIL, source: { serial: 'uci' }, ignored: [EVIL] },
	factory: { serial: EVIL, vendor_id: EVIL }, overrides: { serial: EVIL, vendor_id: EVIL, ploam_password: '********' } });
checkInputs('sfp', load('sfp'), { config: { vendor_name: EVIL, addr_eeprom_0: '0x50' }, a0: { vendor_name: EVIL, hex: [EVIL] } });
checkInputs('pon', load('pon'), { tx_lockout: true, cal_present: true, omcid: { lct_uni: EVIL }, optic_tables: [{ name: EVIL, size: 1 }] });
check('diagnostics', load('diagnostics'), { omcid: { k: EVIL }, optic_status: EVIL, log: [EVIL] });
