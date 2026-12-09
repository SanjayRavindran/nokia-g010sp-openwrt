/* SPDX-License-Identifier: GPL-2.0-only */
'use strict';
'require rpc';
'require ui';
'require view';

var callPon = rpc.declare({ object: 'luci.gpon', method: 'pon' });
var callSet = rpc.declare({ object: 'uci', method: 'set', params: ['config', 'section', 'values'], reject: true });
var callApply = rpc.declare({ object: 'uci', method: 'apply', params: ['timeout', 'rollback'], reject: true });
var callConfirm = rpc.declare({ object: 'uci', method: 'confirm', reject: true });

function isIntIn(v, lo, hi) {
	return /^[0-9]+$/.test(v) && Number(v) >= lo && Number(v) <= hi;
}

function applyChanges() {
	return callApply(90, true).then(function() { return callConfirm(); }).then(function() {
		window.location.reload();
	}, function(err) {
		var msg = (err && err.message) ? err.message : String(err);
		ui.addNotification(null, E('p', [_('Could not save PON & Optical settings: %s').format(msg)]), 'danger');
	});
}

function chkRow(label, box, desc) {
	return E('div', { 'class': 'cbi-value' }, [
		E('label', { 'class': 'cbi-value-title' }, [String(label)]),
		E('div', { 'class': 'cbi-value-field' }, [
			E('label', {}, [box, ' ', String(desc)])
		])
	]);
}

function textRow(label, inp, err, desc) {
	return E('div', { 'class': 'cbi-value' }, [
		E('label', { 'class': 'cbi-value-title' }, [String(label)]),
		E('div', { 'class': 'cbi-value-field' }, [
			inp, err,
			desc ? E('div', { 'class': 'cbi-value-description' }, [String(desc)]) : ''
		])
	]);
}

return view.extend({
	load: function() { return callPon(); },
	render: function(d) {
		d = d || {};
		var om = d.omcid || {}, op = d.gpon_optic || {}, gl = d.gpon_lan || {};
		var notes = [];

		if (d.tx_lockout === true) {
			notes.push(E('div', { 'class': 'alert-message' }, [
				_('Kernel hardware TX lockout is ACTIVE (mod_optic tx_lockout=1, ENPD=0). The BOSA laser cannot transmit regardless of line_enable.')
			]));
		} else if (d.tx_lockout === false) {
			notes.push(E('div', { 'class': 'alert-message warning' }, [
				_('Hardware TX lockout is OFF (tx_lockout=0). Enabling line_enable permits live GPON upstream laser emission.')
			]));
		}

		if (!d.cal_present) {
			notes.push(E('div', { 'class': 'alert-message warning' }, [
				_('Unit factory optical calibration (/etc/config/goi_config + goi_table_laser_ref.csv) is missing or incomplete.')
			]));
		}

		var lineEnable = E('input', { 'type': 'checkbox', 'checked': om.line_enable ? 'checked' : null });
		var gpeApply = E('input', { 'type': 'checkbox', 'checked': om.gpe_apply ? 'checked' : null });
		var mibProfile = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'veip', 'selected': (!om.mib_profile || om.mib_profile === 'veip') ? 'selected' : null }, [_('veip — HGU VEIP (ME 329, Airtel/Nokia/Huawei/ZTE default)')]),
			E('option', { 'value': 'pptp', 'selected': om.mib_profile === 'pptp' ? 'selected' : null }, [_('pptp — SFU PPTP Ethernet UNI (ME 11, pure L2)')]),
			E('option', { 'value': 'custom', 'selected': om.mib_profile === 'custom' ? 'selected' : null }, [_('custom — Custom MIB (/etc/omcid-libre/custom.ini)')])
		]);
		var swdlPol = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'reject', 'selected': om.swdl_policy !== 'stage_ack' ? 'selected' : null }, [_('reject — reject OLT Activate/Commit (safe default)')]),
			E('option', { 'value': 'stage_ack', 'selected': om.swdl_policy === 'stage_ack' ? 'selected' : null }, [_('stage_ack — capture OLT SWDL & ACK virtual ME 7 (flash untouched)')])
		]);
		var swdlRemote = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'placeholder': '192.168.250.1:8765', 'value': String(om.swdl_remote ?? '') });
		var lctCap = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'mgmt', 'selected': om.lct_capture !== 'all' ? 'selected' : null }, [_('mgmt — ARP + unicast to LCT MAC')]),
			E('option', { 'value': 'all', 'selected': om.lct_capture === 'all' ? 'selected' : null }, [_('all — all UNI ingress to CPU (bench mode)')])
		]);
		var lctUni = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'value': String(om.lct_uni ?? '3') });
		var gpeMax = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'value': String(om.gpe_max_writes ?? '256') });
		var gpeWin = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'value': String(om.gpe_window ?? '60') });

		var opApply = E('input', { 'type': 'checkbox', 'checked': op.apply ? 'checked' : null });
		var opLockout = E('input', { 'type': 'checkbox', 'checked': op.tx_lockout !== false ? 'checked' : null });
		var opTables = E('input', { 'type': 'checkbox', 'checked': (op.tables && op.goi_init) ? 'checked' : null });

		var glEn = E('input', { 'type': 'checkbox', 'checked': gl.enabled ? 'checked' : null });
		var glUni = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'value': String(gl.uni ?? '3') });
		var glNetdev = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'value': String(gl.netdev ?? 'lct0') });
		var glMtu = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'value': String(gl.max_frame ?? '2000') });
		var glSpeed = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': '1000', 'selected': String(gl.speed ?? '1000') !== '2500' ? 'selected' : null }, [_('1000 — 1G SGMII (ARB_MODE_DEFAULT)')]),
			E('option', { 'value': '2500', 'selected': String(gl.speed ?? '1000') === '2500' ? 'selected' : null }, [_('2500 — 2.5G HSGMII (ARB_MODE_GIG2_5)')])
		]);

		var eUni = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);
		var eSwdlRem = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);
		var eMax = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);
		var eWin = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);
		var eGlUni = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);
		var eGlDev = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);
		var eGlMtu = E('div', { 'class': 'cbi-value-description', 'style': 'color:#c00' }, ['']);

		var save = E('button', {
			'class': 'cbi-button cbi-button-save important',
			'click': ui.createHandlerFn(this, function() {
				var bad = false;
				var u = lctUni.value.trim(), sr = swdlRemote.value.trim(), mx = gpeMax.value.trim(), wn = gpeWin.value.trim();
				var gu = glUni.value.trim(), gd = glNetdev.value.trim(), gm = glMtu.value.trim();
				eUni.textContent = isIntIn(u, 0, 3) ? '' : (bad = true, _('Must be 0–3'));
				var srOk = sr === '' || /^(\d{1,3}\.){3}\d{1,3}:\d{1,5}$/.test(sr);
				if (srOk && sr !== '') {
					var sp = sr.split(':');
					var pnum = Number(sp[1]);
					srOk = sp[0].split('.').every(function(o) { return Number(o) <= 255; }) && pnum >= 1 && pnum <= 65535;
				}
				eSwdlRem.textContent = srOk ? '' : (bad = true, _('Empty or IPv4:port (e.g. 192.168.250.1:8765)'));
				eMax.textContent = isIntIn(mx, 1, 65535) ? '' : (bad = true, _('Must be 1–65535'));
				eWin.textContent = isIntIn(wn, 1, 3600) ? '' : (bad = true, _('Must be 1–3600 seconds'));
				eGlUni.textContent = isIntIn(gu, 0, 3) ? '' : (bad = true, _('Must be 0–3'));
				eGlDev.textContent = /^[A-Za-z0-9_.-]{1,15}$/.test(gd) ? '' : (bad = true, _('Invalid netdev name'));
				eGlMtu.textContent = isIntIn(gm, 1500, 9000) ? '' : (bad = true, _('Must be 1500–9000'));
				if (bad) return;

				if ((lineEnable.checked && !om.line_enable && !opLockout.checked) ||
				    (!opLockout.checked && op.tx_lockout !== false)) {
					if (!confirm(_('Disabling hardware TX lockout allows live optical laser transmission when line_enable is active. Ensure fiber is properly connected. Continue?')))
						return;
				}
				var tblFlag = opTables.checked ? '1' : '0';
				return Promise.all([
					callSet('omcid', 'main', {
						line_enable: lineEnable.checked ? '1' : '0',
						gpe_apply: gpeApply.checked ? '1' : '0',
						mib_profile: mibProfile.value,
						swdl_policy: swdlPol.value,
						swdl_remote: sr,
						lct_capture: lctCap.value,
						lct_uni: u, gpe_max_writes: mx, gpe_window: wn
					}),
					callSet('gpon_optic', 'main', {
						apply: opApply.checked ? '1' : '0',
						tx_lockout: opLockout.checked ? '1' : '0',
						tables: tblFlag,
						goi_init: tblFlag
					}),
					callSet('gpon_lan', 'main', {
						enabled: glEn.checked ? '1' : '0',
						uni: gu, netdev: gd, max_frame: gm, speed: glSpeed.value
					})
				]).then(applyChanges);
			})
		}, [_('Save & apply')]);

		var tblRows = (d.optic_tables || []).map(function(t) {
			return E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td left' }, [String(t.name)]),
				E('td', { 'class': 'td left' }, [String(t.size) + ' bytes'])
			]);
		});

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, [_('PON & Optical Control')]),
			E('div', { 'class': 'cbi-map-descr' }, [_('Configure OMCI daemon behavior, BOSA/GOI initialization, and the SGMII host interface.')])
		].concat(notes, [
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, [_('OMCI & PON Line (/etc/config/omcid)')]),
				chkRow(_('Enable PON line'), lineEnable, _('Allow FIO_ONU_LINE_ENABLE_SET to activate PLOAM ranging / TX')),
				chkRow(_('Apply OLT GPE provisioning'), gpeApply, _('Allow OLT OMCI messages to write GPE forwarding tables')),
				E('div', { 'class': 'cbi-value' }, [
					E('label', { 'class': 'cbi-value-title' }, [_('OMCI UNI profile')]),
					E('div', { 'class': 'cbi-value-field' }, [mibProfile])
				]),
				E('div', { 'class': 'cbi-value' }, [
					E('label', { 'class': 'cbi-value-title' }, [_('OMCI SWDL policy')]),
					E('div', { 'class': 'cbi-value-field' }, [swdlPol])
				]),
				textRow(_('SWDL & Event Capture Target'), swdlRemote, eSwdlRem, _('Optional VyOS TCP/UDP receiver IPv4:port (e.g. 192.168.250.1:8765) to stream OLT SWDL binaries & OMCI events off-device')),
				E('div', { 'class': 'cbi-value' }, [
					E('label', { 'class': 'cbi-value-title' }, [_('LCT capture mode')]),
					E('div', { 'class': 'cbi-value-field' }, [lctCap])
				]),
				textRow(_('LCT UNI port'), lctUni, eUni, _('3 = SFP SGMII host port')),
				textRow(_('GPE rate-limit writes'), gpeMax, eMax, _('Max GPE writes per window')),
				textRow(_('GPE rate-limit window'), gpeWin, eWin, _('Rate-limit window in seconds'))
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, [_('Optical Driver & GOI (/etc/config/gpon_optic)')]),
				chkRow(_('Apply GOI configuration'), opApply, _('Send board + calibration GOI config on boot')),
				chkRow(_('Hardware TX laser lockout (tx_lockout)'), opLockout, _('Block BOSA TX predriver (ENPD=0) in kernel; uncheck only when fiber is connected')),
				chkRow(_('Load optic tables & GOI init'), opTables, _('Sets both tables=1 and goi_init=1 (required together; runs measurement loop)'))
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, [_('SGMII Host Link (/etc/config/gpon_lan)')]),
				chkRow(_('Configure SGMII link on boot'), glEn, _('Bring up Falcon SGMII link via gpon-lan')),
				textRow(_('UNI index'), glUni, eGlUni, _('3 = SGMII host port')),
				textRow(_('Network device'), glNetdev, eGlDev, _('Default lct0')),
				textRow(_('Max frame size'), glMtu, eGlMtu, _('1518–9000 bytes (requires reboot/restart to apply)'))
			]),
			E('div', { 'class': 'cbi-page-actions' }, [save]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, [_('Calibration & Optical Tables (/etc/optic)') + (d.cal_timestamp ? ' — ' + d.cal_timestamp : '')]),
				E('table', { 'class': 'table' }, tblRows.length ? tblRows : [
					E('tr', { 'class': 'tr' }, [E('td', { 'class': 'td left' }, [E('em', {}, [_('No tables found')])])])
				])
			])
		]));
	},
	handleSave: null, handleSaveApply: null, handleReset: null
});
