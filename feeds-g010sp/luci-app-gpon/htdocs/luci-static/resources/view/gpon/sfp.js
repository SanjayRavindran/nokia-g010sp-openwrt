/* SPDX-License-Identifier: GPL-2.0-only */
'use strict';
'require rpc';
'require ui';
'require view';

var callSfp = rpc.declare({ object: 'luci.gpon', method: 'sfp' });
var callSet = rpc.declare({ object: 'uci', method: 'set', params: ['config', 'section', 'values'], reject: true });
var callApply = rpc.declare({ object: 'uci', method: 'apply', params: ['timeout', 'rollback'], reject: true });
var callConfirm = rpc.declare({ object: 'uci', method: 'confirm', reject: true });

var PRINT = /^[\x20-\x7e]+$/;

function validField(key, v) {
	if (v === '') return true;
	switch (key) {
	case 'vendor_name': case 'vendor_partno': case 'serial_no':
		return v.length <= 16 && PRINT.test(v);
	case 'vendor_rev':
		return v.length <= 4 && PRINT.test(v);
	case 'vendor_oui':
		return /^[0-9a-fA-F]{6}$/.test(v) || /^([0-9a-fA-F]{2}:){2}[0-9a-fA-F]{2}$/.test(v);
	case 'datecode':
		return v.length >= 6 && v.length <= 8 && PRINT.test(v);
	case 'addr_eeprom_0': case 'addr_eeprom_1':
		return /^0[xX][0-9a-fA-F]{1,2}$/.test(v);
	default:
		return true;
	}
}

function row(name, value) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'width': '33%' }, [String(name)]),
		E('td', { 'class': 'td left' }, [value == null || value === '' ? E('em', {}, [_('Not available')]) : String(value)])
	]);
}

function applyChanges() {
	return callApply(90, true).then(function() { return callConfirm(); }).then(function() {
		window.location.reload();
	}, function(err) {
		var msg = (err && err.message) ? err.message : String(err);
		ui.addNotification(null, E('p', [_('Could not save SFP EEPROM settings: %s').format(msg)]), 'danger');
	});
}

return view.extend({
	load: function() { return callSfp(); },
	render: function(d) {
		d = d || {};
		var cfg = d.config || {};
		var a0 = d.a0 || null, a2 = d.a2 || null;

		var eepromChk = E('input', { 'type': 'checkbox', 'checked': cfg.eeprom ? 'checked' : null });
		var quirkSel = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': '0', 'selected': cfg.host_quirk !== '1' ? 'selected' : null }, [_('0 — Nokia G-010S-P (ALCL)')]),
			E('option', { 'value': '1', 'selected': cfg.host_quirk === '1' ? 'selected' : null }, [_('1 — Huawei MA5671A host quirk')])
		]);

		var textFields = [
			['addr_eeprom_0', _('I2C A0h address'), _('Default 0x50'), cfg.addr_eeprom_0],
			['addr_eeprom_1', _('I2C A2h DDM address'), _('Default 0x51'), cfg.addr_eeprom_1],
			['vendor_name', _('Vendor name override'), _('Up to 16 ASCII characters; empty = default'), cfg.vendor_name],
			['vendor_partno', _('Vendor part number override'), _('Up to 16 ASCII characters; empty = default'), cfg.vendor_partno],
			['vendor_rev', _('Vendor revision override'), _('Up to 4 ASCII characters; empty = default'), cfg.vendor_rev],
			['vendor_oui', _('Vendor OUI override'), _('6 hex or xx:xx:xx; empty = default'), cfg.vendor_oui],
			['serial_no', _('SFP serial override'), _('Up to 16 ASCII characters; empty = factory'), cfg.serial_no],
			['datecode', _('Date code override'), _('6 to 8 ASCII characters (YYMMDD); empty = factory'), cfg.datecode]
		];

		var inputs = {}, errs = {};
		var formRows = [
			E('div', { 'class': 'cbi-value' }, [
				E('label', { 'class': 'cbi-value-title' }, [_('Emulate SFP EEPROM / DDM')]),
				E('div', { 'class': 'cbi-value-field' }, [
					E('label', {}, [eepromChk, ' ', _('Enable VPE1 SFF-8472 EEPROM & live DDM updates')])
				])
			]),
			E('div', { 'class': 'cbi-value' }, [
				E('label', { 'class': 'cbi-value-title' }, [_('Host compatibility quirk')]),
				E('div', { 'class': 'cbi-value-field' }, [quirkSel])
			])
		];

		textFields.forEach(function(item) {
			var k = item[0];
			var inp = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'value': String(item[3] || '') });
			var err = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);
			inputs[k] = inp; errs[k] = err;
			inp.addEventListener('input', function() {
				err.textContent = validField(k, inp.value.trim()) ? '' : _('Invalid value for %s').format(item[1]);
			});
			formRows.push(E('div', { 'class': 'cbi-value' }, [
				E('label', { 'class': 'cbi-value-title' }, [item[1]]),
				E('div', { 'class': 'cbi-value-field' }, [
					inp, err,
					E('div', { 'class': 'cbi-value-description' }, [item[2]])
				])
			]));
		});

		var save = E('button', {
			'class': 'cbi-button cbi-button-save important',
			'click': ui.createHandlerFn(this, function() {
				var vals = {
					eeprom: eepromChk.checked ? '1' : '0',
					host_quirk: quirkSel.value
				};
				var bad = false;
				textFields.forEach(function(item) {
					var k = item[0], v = inputs[k].value.trim();
					if (!validField(k, v)) { bad = true; errs[k].textContent = _('Invalid value for %s').format(item[1]); }
					vals[k] = v;
				});
				if (bad) return;
				return callSet('sfp_eeprom', 'default', vals).then(applyChanges);
			})
		}, [_('Save & apply')]);

		var liveRows = [
			row(_('A0h Vendor / OUI'), a0 ? (a0.vendor_name + ' (' + a0.vendor_oui + ')') : null),
			row(_('A0h Part / Rev'), a0 ? (a0.vendor_partno + ' rev ' + (a0.vendor_rev || '-')) : null),
			row(_('A0h Serial / Datecode'), a0 ? (a0.serial_no + ' / ' + (a0.datecode || '-')) : null),
			row(_('A2h Temp / Vcc'), a2 ? (a2.temp_c.toFixed(1) + ' °C / ' + a2.vcc_v.toFixed(3) + ' V') : null),
			row(_('A2h TX Bias / TX Power'), a2 ? (a2.bias_ma.toFixed(2) + ' mA / ' + a2.tx_mw.toFixed(4) + ' mW') : null),
			row(_('A2h RX Power'), a2 ? (a2.rx_mw.toFixed(4) + ' mW') : null),
			row(_('A2h Alarms / Warnings'), a2 ? (a2.alarm_flags + ' / ' + a2.warning_flags) : null)
		];

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, [_('SFP EEPROM & SFF-8472 DDM')]),
			E('div', { 'class': 'cbi-map-descr' }, [_('Configure VPE1 I2C EEPROM identities exposed to the host switch/router and inspect live A0h/A2h pages.')]),
			E('div', { 'class': 'cbi-section' }, [E('h3', {}, [_('Configuration (/etc/config/sfp_eeprom)')])].concat(formRows)),
			E('div', { 'class': 'cbi-page-actions' }, [save]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, [_('Live EEPROM Readout')]),
				E('table', { 'class': 'table' }, liveRows),
				a0 ? E('pre', { 'style': 'overflow:auto;font-size:12px' }, ['A0h 0x00..0x5F\n' + (a0.hex || []).join('\n')]) : '',
				a2 ? E('pre', { 'style': 'overflow:auto;font-size:12px' }, ['A2h 0x60..0x77\n' + (a2.hex || []).join('\n')]) : ''
			])
		]);
	},
	handleSave: null, handleSaveApply: null, handleReset: null
});
