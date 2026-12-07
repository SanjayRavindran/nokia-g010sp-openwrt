/* SPDX-License-Identifier: GPL-2.0-only */
'use strict';
'require rpc';
'require ui';
'require view';

var callIdentity = rpc.declare({ object: 'luci.gpon', method: 'identity' });
var callSet = rpc.declare({ object: 'uci', method: 'set', params: ['config', 'section', 'values'], reject: true });
var callDel = rpc.declare({ object: 'uci', method: 'delete', params: ['config', 'section', 'options'], reject: true });
var callApply = rpc.declare({ object: 'uci', method: 'apply', params: ['timeout', 'rollback'], reject: true });
var callConfirm = rpc.declare({ object: 'uci', method: 'confirm', reject: true });

var PRINT = /^[\x20-\x7e]+$/;
var HEX = /^[0-9a-fA-F]+$/;
var SECRET = { ploam_password: 10, registration_id: 36 };
var REARM = ['serial', 'ploam_password', 'registration_id'];

/* name, label, help. Same rules as gpon-identity (V10); empty = factory value. */
var fields = [
	['serial', _('GPON serial'), _('4 letters + 8 hex, e.g. ABCD12345678')],
	['ploam_password', _('PLOAM password'), _('Up to 10 ASCII characters, 20 hex, or 10 bytes as 0xHH 0xHH ...')],
	['registration_id', _('Registration ID / LOID (G.987)'), _('Up to 36 ASCII characters, 72 hex, or 36 bytes 0xHH ...')],
	['vendor_id', _('Vendor ID'), _('1 to 4 ASCII characters')],
	['hw_version', _('Hardware version'), _('1 to 14 ASCII characters')],
	['equipment_id', _('Equipment ID'), _('1 to 20 ASCII characters')],
	['omcc_version', _('OMCC version'), _('1 hex byte, e.g. a0')],
	['sw_version0', _('Software version, image 0'), _('1 to 14 ASCII characters')],
	['sw_version1', _('Software version, image 1'), _('1 to 14 ASCII characters')],
	['sw_active', _('Active image'), _('0 or 1')],
	['sw_committed', _('Committed image'), _('0 or 1')],
	['sw_valid0', _('Image 0 valid flag'), _('0 or 1')],
	['sw_valid1', _('Image 1 valid flag'), _('0 or 1')],
	['mac_host', _('Host MAC (host)'), _('aa:bb:cc:dd:ee:ff')],
	['mac_lct', _('LCT MAC (lct0)'), _('aa:bb:cc:dd:ee:ff')]
];

function bounded(v, lo, hi) { return v.length >= lo && v.length <= hi && PRINT.test(v); }

function valid(field, v) {
	if (v === '') return true;
	if (SECRET[field]) {
		var n = SECRET[field];
		if (new RegExp('^0[xX][0-9a-fA-F]{2}( 0[xX][0-9a-fA-F]{2}){' + (n - 1) + '}$').test(v)) return true;
		if (v.length === n * 2 && HEX.test(v)) return true;
		return bounded(v, 1, n);
	}
	switch (field) {
	case 'serial': return /^[A-Za-z]{4}[0-9A-Fa-f]{8}$/.test(v);
	case 'vendor_id': return bounded(v, 1, 4);
	case 'hw_version': case 'sw_version0': case 'sw_version1': return bounded(v, 1, 14);
	case 'equipment_id': return bounded(v, 1, 20);
	case 'omcc_version': return /^(0[xX])?[0-9a-fA-F]{1,2}$/.test(v);
	case 'sw_active': case 'sw_committed': case 'sw_valid0': case 'sw_valid1': return /^[01]$/.test(v);
	default:
		if (!/^([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}$/.test(v)) return false;
		if (parseInt(v.slice(0, 2), 16) & 1) return false;
		return !/^(00:){5}00$/.test(v);
	}
}

function factoryText(key, f) {
	var v = f[key];
	if (v == null || v === '') return _('no factory value');
	return String(v);
}

function applyIdentity() {
	return callApply(90, true).then(function() { return callConfirm(); }).then(function() {
		window.location.reload();
	}, function(err) {
		var msg = (err && err.message) ? err.message : String(err);
		ui.addNotification(null, E('p', [_('Could not save the identity: %s').format(msg)]), 'danger');
	});
}

return view.extend({
	load: function() { return callIdentity(); },

	render: function(id) {
		id = id || {};
		var factory = id.factory || {}, eff = id.effective || {}, ov = id.overrides || {};
		var inputs = {}, clears = {}, errs = {};
		var rows = fields.map(function(item) {
			var key = item[0], secret = !!SECRET[key], isSet = ov[key] != null && ov[key] !== '';
			var inp = E('input', { 'type': secret ? 'password' : 'text', 'class': 'cbi-input-text',
				'autocomplete': 'off', 'spellcheck': 'false',
				'value': secret ? '' : (isSet ? String(ov[key]) : ''),
				'placeholder': secret ? (isSet ? _('set; empty = unchanged') : factoryText(key, factory)) : factoryText(key, factory) });
			var err = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);
			inputs[key] = inp; errs[key] = err;
			var extra = [];
			if (secret && isSet) {
				clears[key] = E('input', { 'type': 'checkbox' });
				extra.push(E('label', {}, [clears[key], ' ', _('Delete override')]));
			}
			inp.addEventListener('input', function() {
				err.textContent = valid(key, inp.value.trim()) ? '' : _('Invalid format for %s').format(item[1]);
			});
			return E('div', { 'class': 'cbi-value' }, [
				E('label', { 'class': 'cbi-value-title' }, [item[1]]),
				E('div', { 'class': 'cbi-value-field' }, [inp, err].concat(extra, [
					E('div', { 'class': 'cbi-value-description' }, [
						item[2], E('br'), E('strong', {}, [_('Factory: ')]), factoryText(key, factory),
						' | ', E('strong', {}, [_('Effective: ')]), factoryText(key, eff),
						(eff[key] && (eff.source || {})[key] === 'uci') ? ' (' + _('UCI override') + ')' : ''
					])]))
			]);
		});

		var self = this;
		var save = E('button', { 'class': 'cbi-button cbi-button-save important', 'click': ui.createHandlerFn(self, function() {
			var set = {}, del = [], bad = false, rearm = false;
			fields.forEach(function(item) {
				var key = item[0], v = inputs[key].value.trim(), secret = !!SECRET[key];
				var was = ov[key] != null && ov[key] !== '';
				if (!valid(key, v)) { bad = true; errs[key].textContent = _('Invalid format for %s').format(item[1]); return; }
				if (secret) {
					if (clears[key] && clears[key].checked) { del.push(key); rearm = rearm || REARM.indexOf(key) >= 0; }
					else if (v !== '') { set[key] = v; rearm = rearm || REARM.indexOf(key) >= 0; }
					return;
				}
				if (v === '') { if (was) { del.push(key); rearm = rearm || REARM.indexOf(key) >= 0; } }
				else if (v !== String(ov[key] || '')) { set[key] = v; rearm = rearm || REARM.indexOf(key) >= 0; }
			});
			if (bad) return;
			if (!Object.keys(set).length && !del.length) return;
			if (rearm)
				ui.addNotification(null, E('p', [_('Changing the serial, PLOAM password or registration id forces a re-ranging (GTC off/on): the GPON link drops when applied.')]), 'warning');
			var p = Promise.resolve();
			if (Object.keys(set).length) p = p.then(function() { return callSet('gpon', 'identity', set); });
			if (del.length) p = p.then(function() { return callDel('gpon', 'identity', del); });
			return p.then(applyIdentity);
		}) }, [_('Save & apply')]);

		var restore = E('button', {
			'class': 'cbi-button cbi-button-remove',
			'click': ui.createHandlerFn(this, function() {
				var keys = fields.map(function(i) { return i[0]; }).filter(function(k) {
					return ov[k] != null && ov[k] !== '';
				});
				if (!keys.length) return;
				if (!confirm(_('All overrides will be cleared and the stick will use the factory values. Continue?')))
					return;
				return callDel('gpon', 'identity', keys).then(applyIdentity);
			})
		}, [_('Restore factory values')]);

		var notes = [];
		if (id.error)
			notes.push(E('div', { 'class': 'alert-message warning' }, [String(id.error)]));
		if ((eff.ignored || []).length)
			notes.push(E('div', { 'class': 'alert-message warning' },
				[_('Overrides rejected by the service (the factory value is used): %s').format(eff.ignored.join(', '))]));
		notes.push(E('div', { 'class': 'alert-message' },
			[_('Empty fields use immutable factory U-Boot/RO values. Secrets are stored in /etc/config/gpon and never sent to the browser.')]));

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, [_('GPON — ONU Identity')]),
			E('div', { 'class': 'cbi-map-descr' }, [_('Identity and OMCI attributes presented to the OLT (Factory vs Effective vs UCI Override).')])
		].concat(notes, [E('div', { 'class': 'cbi-section' }, rows),
			E('div', { 'class': 'cbi-page-actions' }, [save, ' ', restore])]));
	},
	handleSave: null, handleSaveApply: null, handleReset: null
});
