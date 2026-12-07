/* SPDX-License-Identifier: GPL-2.0-only */
'use strict';
'require dom';
'require rpc';
'require ui';
'require view';

var callDiag = rpc.declare({ object: 'luci.gpon', method: 'diagnostics' });

function preBlock(title, text) {
	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, [String(title)]),
		E('pre', { 'style': 'overflow:auto;max-height:320px;font-size:12px' }, [
			text && text !== '' ? String(text) : _('(empty)')
		])
	]);
}

function build(d) {
	d = d || {};
	return E('div', {}, [
		preBlock(_('OMCI Daemon Status (/var/run/omcid/status.json)'), JSON.stringify(d.omcid || {}, null, 2)),
		preBlock(_('Health & Fault Monitor (/var/run/gpon-monit/status.json)'), JSON.stringify(d.monit || { status: 'not running' }, null, 2)),
		preBlock(_('Hardware IGMP Snooping (/var/run/gpon-igmp/status.json)'), JSON.stringify(d.igmp || { status: 'not running' }, null, 2)),
		preBlock(_('SyncE / SGMII Squelch (/proc/driver/onu/synce)'), d.synce_proc || _('(unavailable)')),
		preBlock(_('Optic Version & Driver Status'),
			(d.optic_version ? d.optic_version + '\n\n' : '') + (d.optic_status || '')),
		preBlock(_('Optic Temperatures (/proc/driver/optic/temperatures)'), d.optic_temperatures),
		preBlock(_('Optic Monitor & Gainset Calibration'),
			(d.optic_monitor || '') + (d.optic_gainset ? '\n\n' + d.optic_gainset : '')),
		preBlock(_('Silicon eFuses (gpon-cal fuses)'), d.fuses ? JSON.stringify(d.fuses, null, 2) : _('(unavailable)')),
		preBlock(_('GTC PHY, BWmap & AES Status (/proc/driver/onu/gtc, key redacted)'), d.gtc_proc || _('(unavailable)')),
		preBlock(_('GPE Packet Engine Status (/proc/driver/onu/gpe_status)'), d.gpe_status),
		preBlock(_('GPON / OMCI / Optic / SFP Syslog (masked)'), (d.log || []).join('\n'))
	]);
}

return view.extend({
	load: function() { return callDiag(); },
	render: function(d) {
		var box = E('div', {}, [build(d)]);
		var refresh = E('button', {
			'class': 'cbi-button cbi-button-action',
			'click': ui.createHandlerFn(this, function() {
				return callDiag().then(function(r) { dom.content(box, build(r)); });
			})
		}, [_('Refresh diagnostics')]);
		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, [_('GPON — Diagnostics')]),
			E('div', { 'class': 'cbi-page-actions' }, [refresh]),
			box
		]);
	},
	handleSave: null, handleSaveApply: null, handleReset: null
});
