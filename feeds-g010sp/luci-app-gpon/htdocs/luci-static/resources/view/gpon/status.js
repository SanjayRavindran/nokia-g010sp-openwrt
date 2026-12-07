/* SPDX-License-Identifier: GPL-2.0-only */
'use strict';
'require dom';
'require poll';
'require rpc';
'require view';

var callStatus = rpc.declare({ object: 'luci.gpon', method: 'status' });

var PLOAM = {
	O0: _('Inactive'), O1: _('Initial'), O2: _('Standby'), O3: _('Serial number'),
	O4: _('Ranging'), O5: _('Operation (registered)'), O6: _('POPUP'), O7: _('Emergency stop')
};

var OPTIC_STATES = {
	0: 'Reset', 1: 'Boot', 2: 'Init', 3: 'Config', 4: 'Table Init',
	5: 'Table Calc', 6: 'GoI Init', 7: 'BOSA/OMU Init', 8: 'Calibrate', 9: 'Run', 10: 'Error'
};

function dbm(mw) {
	if (mw == null) return null;
	if (mw <= 0) return _('no signal');
	return (10 * Math.log(mw) / Math.LN10).toFixed(2) + ' dBm';
}

function yn(b, yesText, noText) {
	if (b == null) return null;
	return b ? (yesText || _('Yes')) : (noText || _('No'));
}

function row(name, value, hint) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'width': '33%' }, [String(name)]),
		E('td', { 'class': 'td left' }, [
			value == null ? E('em', {}, [_('Not available')]) : String(value),
			hint ? E('div', { 'class': 'cbi-value-description' }, [String(hint)]) : ''
		])
	]);
}

function section(title, rows) {
	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, [String(title)]),
		E('table', { 'class': 'table' }, rows)
	]);
}

function build(d) {
	var nodes = [];
	if (d.error)
		nodes.push(E('div', { 'class': 'alert-message warning' }, [String(d.error)]));
	else if (!d.onu_dev || !d.optic_dev)
		nodes.push(E('div', { 'class': 'alert-message warning' },
			[_('Could not open %s%s. The GPON drivers are not loaded or permissions are missing.')
				.format(d.onu_dev ? '' : '/dev/onu0 ', d.optic_dev ? '' : '/dev/optic0')]));

	if (d.tx_lockout === true) {
		nodes.push(E('div', { 'class': 'alert-message' }, [
			_('TX laser predriver hardware lockout active (tx_lockout=1, ENPD=0). RX/BOSA/DDM telemetry runs safely with TX physically disabled.')
		]));
	} else if (d.tx_lockout === false) {
		nodes.push(E('div', { 'class': 'alert-message warning' }, [
			_('Hardware TX lockout is OFF (tx_lockout=0); laser TX obeys OMCI/PLOAM enable.')
		]));
	}

	var om = d.omcid || {};
	var omText = om.omcid || (om.ploam_state != null ? 'running (PLOAM ' + om.ploam_state + ')' : null);
	if (om.omcid == null && om.line_enable != null)
		omText = (om.line_enable ? _('Line enabled') : _('Line disabled')) +
			(om.gpe_apply ? _(', GPE OLT-managed') : _(', GPE dry-run'));

	var ponRows = [
		row(_('TX hardware lockout'), d.tx_lockout == null ? null : (d.tx_lockout ? _('LOCKED OFF (ENPD=0)') : _('Unlocked'))),
		row(_('PLOAM state'), d.ploam ? d.ploam + ' - ' + (PLOAM[d.ploam] || '') : null),
		row(_('ONU ID'), d.onu_id),
		row(_('Optical receiver / transmitter'),
			d.rx_enable == null ? null : (_('RX: ') + yn(d.rx_enable, _('Enabled'), _('Disabled')) +
			' | ' + _('TX: ') + yn(d.tx_enable, _('Enabled'), _('Disabled')))),
		row(_('CDR / Signal status'),
			d.pll_lock_status == null ? null : (
				_('PLL: ') + yn(d.pll_lock_status, _('Locked'), _('Unlocked')) +
				' | ' + _('LOS: ') + yn(d.loss_of_signal, _('Active'), _('Clear')) +
				' | ' + _('LOL: ') + yn(d.loss_of_lock, _('Active'), _('Clear')))),
		row(_('OMCI daemon'), omText)
	];
	nodes.push(section(_('Laser Safety & PON Link'), ponRows));

	var rx = d.rx_mw;
	var biasText = d.bias_ma == null ? null : d.bias_ma.toFixed(2) + ' mA' +
		(d.bias_lut_ma != null && d.tx_enable === false ? ' (' + _('LUT setpoint: ') + d.bias_lut_ma.toFixed(2) + ' mA)' : '');
	var tempText = d.temperature_c == null ? null : d.temperature_c.toFixed(1) + ' °C' +
		(d.bosa_temp_c != null ? ' (' + _('BOSA: ') + d.bosa_temp_c.toFixed(1) + ' °C)' : '');
	var vapdText = d.vapd_v == null ? null : d.vapd_v.toFixed(2) + ' V' +
		(d.vapd_target_v != null ? ' (' + _('target: ') + d.vapd_target_v.toFixed(2) + ' V, ' +
		(d.vapd_en ? _('enabled') : _('disabled')) + ')' : '');

	var optRows = [
		row(_('Optic FSM state'), d.optic_state == null ? null : d.optic_state + ' - ' + (OPTIC_STATES[d.optic_state] || '')),
		row(_('1490 nm RX power'), rx == null ? null : rx.toFixed(4) + ' mW (' + dbm(rx) + ')'),
		row(_('TX power'), d.tx_mw == null ? null : d.tx_mw.toFixed(4) + ' mW (' + dbm(d.tx_mw) + ')',
			_('Estimated with laser model; non-null only when TX active and PLOAM in O3–O5.')),
		row(_('Laser bias current'), biasText),
		row(_('SoC die / BOSA temperature'), tempText),
		row(_('Thermal alarms'), d.temp_alarm_yellow == null ? null :
			(_('Yellow: ') + yn(d.temp_alarm_yellow, _('ALARM'), _('OK')) +
			' | ' + _('Red: ') + yn(d.temp_alarm_red, _('ALARM'), _('OK')))),
		row(_('VAPD bias voltage'), vapdText),
		row(_('1490 nm RSSI sense'), d.rssi1490_mv == null ? null :
			d.rssi1490_mv.toFixed(2) + ' mV / ' + (d.rssi1490_ua != null ? d.rssi1490_ua.toFixed(2) : '0.00') + ' µA')
	];
	if (d.rssi1550_mv != null || d.rf1550_mv != null) {
		optRows.push(row(_('1550 nm video overlay ADC'),
			(d.rssi1550_mv != null ? d.rssi1550_mv.toFixed(2) : '-') + ' mV (RSSI) / ' +
			(d.rf1550_mv != null ? d.rf1550_mv.toFixed(2) : '-') + ' mV (RF)'));
	}
	nodes.push(section(_('Optical & BOSA Diagnostics'), optRows));

	if (d.gtc) {
		var g = d.gtc;
		var eqdText = g.eqd_bits == null ? null : g.eqd_bits + ' bits (' +
			(g.eqd_ns / 1000).toFixed(2) + ' µs, ' +
			(g.ranged_delay_enable ? _('ranged') : _('pre-assigned')) + ')';
		var ponText = g.pon_id ? g.pon_id + ' (ODN Class ' + (g.odn_class || '-') +
			', ' + _('Reach Extender: ') + yn(g.reach_extender, _('Yes'), _('No')) + ')' : null;
		var gtcRows = [
			row(_('FEC status'), _('DS: ') + yn(g.ds_fec_enable, _('Enabled'), _('Disabled')) +
				' | ' + _('US: ') + yn(g.us_fec_enable, _('Enabled'), _('Disabled'))),
			row(_('Ranging EqD'), eqdText),
			row(_('BIP-8 / HEC errors'), g.bip_errors == null ? null :
				_('BIP: ') + g.bip_errors + ' | ' + _('HEC corr/uncorr: ') +
				g.hec_corr + '/' + g.hec_uncorr),
			row(_('FEC codewords'), g.fec_bytes_corr == null ? null :
				_('Corr bytes: ') + g.fec_bytes_corr + ' | ' + _('Words corr/uncorr: ') +
				g.fec_words_corr + '/' + g.fec_words_uncorr),
			row(_('GEM frames (RX / TX)'), g.rx_gem_frames == null ? null :
				_('RX: ') + g.rx_gem_frames + ' (' + _('drop: ') + g.rx_gem_dropped + ')' +
				' | ' + _('TX: ') + g.tx_gem_frames),
			row(_('OLT PON-ID / ODN class'), ponText)
		];
		nodes.push(section(_('GTC PHY & Link Quality'), gtcRows));
	}

	var a0 = d.sfp_a0 || null, sddm = d.sfp_ddm || null;
	var sfpIdent = a0 ? (a0.vendor_name + ' / ' + a0.vendor_partno + ' rev ' + (a0.vendor_rev || '-') +
		' (SN: ' + a0.serial_no + ')') : null;
	var ddmText = sddm ? (_('Temp: ') + sddm.temp_c.toFixed(1) + ' °C, ' +
		_('Vcc: ') + sddm.vcc_v.toFixed(3) + ' V, ' +
		_('Bias: ') + sddm.bias_ma.toFixed(2) + ' mA, ' +
		_('Tx: ') + sddm.tx_mw.toFixed(4) + ' mW, ' +
		_('Rx: ') + sddm.rx_mw.toFixed(4) + ' mW') : null;
	var hwRows = [
		row(_('SFP A0h identity'), sfpIdent),
		row(_('SFP A2h DDM'), ddmText),
		row(_('SGMII host link (lct0)'),
			(d.sgmii_carrier == null ? _('Unknown') : (d.sgmii_carrier ? _('Up') : _('Down'))) +
			(d.lct0_mac ? ' (' + d.lct0_mac + ')' : '')),
		row(_('Packet Engine firmware'), d.pe_version),
		row(_('Factory calibration'), d.cal_timestamp),
		row(_('Factory partition (RO)'), d.factory_mtd || _('Not detected'))
	];
	nodes.push(section(_('SFP DDM & Hardware'), hwRows));

	return E('div', {}, nodes);
}

return view.extend({
	load: function() { return callStatus(); },
	render: function(d) {
		var box = E('div', {}, [build(d || {})]);
		poll.add(function() {
			return callStatus().then(function(r) { dom.content(box, build(r || {})); });
		}, 5);
		return E('div', { 'class': 'cbi-map' }, [E('h2', {}, [_('Nokia G-010S-P — GPON Status')]), box]);
	},
	handleSave: null, handleSaveApply: null, handleReset: null
});
