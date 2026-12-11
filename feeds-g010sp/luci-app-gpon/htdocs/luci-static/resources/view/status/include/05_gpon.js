/* SPDX-License-Identifier: GPL-2.0-only */
'use strict';
'require baseclass';
'require rpc';

var callStatus = rpc.declare({ object: 'luci.gpon', method: 'status' });
var callSystemInfo = rpc.declare({ object: 'system', method: 'info' });
var callSystemBoard = rpc.declare({ object: 'system', method: 'board' });

var PLOAM = {
	O0: _('Inactive'), O1: _('Initial'), O2: _('Standby'), O3: _('Serial number'),
	O4: _('Ranging'), O5: _('Operation (registered)'), O6: _('POPUP'), O7: _('Emergency stop')
};

var OPTIC_STATES = {
	0: 'Reset', 1: 'Boot', 2: 'Init', 3: 'Config', 4: 'Table Init',
	5: 'Table Calc', 6: 'GoI Init', 7: 'BOSA/OMU Init', 8: 'Calibrate', 9: 'Run', 10: 'Error'
};

var BP_TYPES = {
	0: 'Auto', 1: 'PPTP UNI', 2: '802.1p Map', 3: 'Map/IW', 4: 'IP Host', 5: 'GEM IW', 6: 'MC GEM', 11: 'VEIP UNI'
};

var _prev = null;
var _base = null;
var _latest = null;
var _sysInfo = {};
var _boardCache = null;
var _frozenData = null;
var _frozenSysInfo = null;
var _frozenRates = null;
var _pollSeq = 0;
var _paused = false;
var _showStockBlocks = false;
var _filterText = '';

var CSS_TEXT = [
	'.gpon-ov-wrap{width:100%;max-width:100%;box-sizing:border-box;-webkit-text-size-adjust:100%;}',
	'.gpon-ov-bar{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:6px;padding:8px 10px;border:1px solid rgba(128,128,128,0.28);border-radius:8px;background:rgba(128,128,128,0.05);margin-bottom:6px;}',
	'.gpon-ov-bar-left,.gpon-ov-bar-right{display:flex;flex-wrap:wrap;align-items:center;gap:6px;}',
	'.gpon-ov-tools{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:6px;padding:5px 8px;border:1px solid rgba(128,128,128,0.2);border-radius:6px;background:rgba(128,128,128,0.03);margin-bottom:8px;}',
	'.gpon-ov-pills{display:flex;flex-wrap:wrap;gap:5px;align-items:center;}',
	'.gpon-ov-pill{display:inline-block;padding:2px 8px;border-radius:12px;font-size:11px;font-weight:600;border:1px solid rgba(2,117,216,0.35);background:rgba(2,117,216,0.08);color:inherit;text-decoration:none;cursor:pointer;}',
	'.gpon-ov-pill:hover{background:rgba(2,117,216,0.18);}',
	'.gpon-ov-search{padding:4px 8px;font-size:12px;border:1px solid rgba(128,128,128,0.38);border-radius:4px;min-width:170px;background:transparent;color:inherit;}',
	'.gpon-host-grid{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:8px;margin:6px 0 8px 0;}',
	'.gpon-host-card{border:1px solid rgba(128,128,128,0.26);border-radius:7px;background:rgba(128,128,128,0.03);overflow:hidden;min-width:0;}',
	'.gpon-host-tbl{width:100%;border-collapse:collapse;font-size:12px;table-layout:fixed;}',
	'.gpon-host-tbl tr{border-bottom:1px solid rgba(128,128,128,0.16);}',
	'.gpon-host-tbl tr:last-child{border-bottom:none;}',
	'.gpon-host-tbl td{padding:5px 8px;vertical-align:middle;word-break:break-word;}',
	'.gpon-host-lbl{width:88px;font-weight:700;font-size:11px;text-transform:uppercase;letter-spacing:0.03em;opacity:0.82;white-space:nowrap;}',
	'.gpon-host-st{width:84px;text-align:right;white-space:nowrap;}',
	'.gpon-mini-bar{height:4px;border-radius:2px;background:rgba(128,128,128,0.22);overflow:hidden;margin-top:3px;max-width:160px;}',
	'.gpon-mini-bar>i{display:block;height:100%;border-radius:2px;}',
	'.gpon-stock-hidden{display:none !important;}',
	'.gpon-kpi-grid{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:8px;margin:6px 0 10px 0;}',
	'.gpon-hero{margin:0 0 14px 0;}',
	'.gpon-hero-verdict{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:8px;padding:12px 18px;border-radius:14px;color:#fff;font-weight:600;font-size:16px;margin-bottom:10px;box-shadow:0 2px 6px rgba(0,0,0,0.25);}',
	'.gpon-hero-verdict small{font-weight:400;font-size:12px;opacity:0.95;}',
	'.gpon-detbtn{margin-left:10px;}',
	'.gpon-hero-grid{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:10px;}',
	'.gpon-hero-tile{border-radius:14px;padding:12px 14px;background:rgba(128,128,128,0.07);box-shadow:0 1px 3px rgba(0,0,0,0.22),0 1px 2px rgba(0,0,0,0.14);min-width:0;display:flex;flex-direction:column;gap:6px;}',
	'.gpon-hero-addr{grid-column:span 2;background:rgba(67,160,71,0.10);box-shadow:0 0 0 2px rgba(67,160,71,0.55),0 1px 3px rgba(0,0,0,0.2);}',
	'.gpon-addr-ip{font-size:34px;font-weight:700;letter-spacing:-0.01em;line-height:1.1;word-break:break-all;}',
	'.gpon-addr-row{display:flex;flex-wrap:wrap;gap:6px;}',
	'.gpon-chip{display:inline-block;padding:3px 10px;border-radius:12px;color:#fff;font-size:11px;font-weight:600;white-space:nowrap;}',
	'.gpon-tchip{display:inline-block;padding:2px 9px;border-radius:12px;font-size:11px;font-weight:600;white-space:nowrap;}',
	'.gpon-hero-lbl,.gpon-mt-lbl{display:flex;align-items:center;justify-content:space-between;gap:6px;}',
	'.gpon-hero-lbl>span:first-child{font-size:11px;text-transform:uppercase;letter-spacing:0.07em;opacity:0.72;font-weight:600;}',
	'.gpon-hero-big{display:flex;align-items:baseline;gap:6px;line-height:1.05;}',
	'.gpon-hero-num{font-size:34px;font-weight:700;letter-spacing:-0.01em;}',
	'.gpon-hero-unit{font-size:14px;font-weight:500;opacity:0.65;}',
	'.gpon-total{display:flex;justify-content:space-between;align-items:baseline;font-size:13px;border-top:1px solid rgba(128,128,128,0.25);padding-top:5px;}',
	'.gpon-total small{opacity:0.7;font-size:11px;text-transform:uppercase;letter-spacing:0.05em;}',
	'.gpon-total b{font-size:16px;font-weight:700;}',
	'.gpon-i{display:inline-flex;align-items:center;justify-content:center;width:17px;height:17px;border-radius:50%;border:1.5px solid rgba(128,128,128,0.7);font:italic 700 11px Georgia,serif;opacity:0.75;cursor:pointer;flex:none;-webkit-user-select:none;user-select:none;}',
	'.gpon-i:hover{opacity:1;background:rgba(30,136,229,0.18);border-color:#1E88E5;}',
	'.gpon-row-info{display:none;font-size:11.5px;line-height:1.4;opacity:0.88;margin-top:4px;padding:6px 8px;border-radius:8px;background:rgba(30,136,229,0.08);}',
	'.gpon-row-info.open,.gpon-info-all .gpon-row-info{display:block;}',
	'.gpon-gauge{position:relative;height:10px;border-radius:5px;margin:4px 0 2px 0;}',
	'.gpon-gauge-mark{position:absolute;top:-4px;width:4px;height:18px;margin-left:-2px;border-radius:2px;background:#fff;border:2px solid #222;box-sizing:border-box;}',
	'.gpon-fbar{position:relative;height:16px;border-radius:8px;background:rgba(90,100,115,0.40);overflow:hidden;margin-bottom:3px;}',
	'.gpon-fbar>i{display:block;height:100%;border-radius:8px;}',
	'.gpon-fbar>span{position:absolute;left:8px;top:0;line-height:16px;font-size:10.5px;font-weight:700;color:#fff;text-shadow:0 0 2px #000,0 0 3px #000,0 0 4px #000;white-space:nowrap;}',
	'.gpon-segs{display:flex;gap:3px;margin:4px 0 2px 0;}',
	'.gpon-seg{display:block;flex:1;height:10px;border-radius:5px;}',
	'.gpon-sens{border-radius:14px;padding:12px 14px 14px 14px;margin:0 0 14px 0;background:rgba(128,128,128,0.05);box-shadow:0 1px 3px rgba(0,0,0,0.2);}',
	'.gpon-sens-title{font-size:17px;font-weight:600;margin-bottom:2px;}',
	'.gpon-sens-h{font-size:11px;text-transform:uppercase;letter-spacing:0.08em;opacity:0.7;font-weight:600;margin:12px 0 6px 0;}',
	'.gpon-mt-grid{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:10px;}',
	'.gpon-mt{border-radius:12px;padding:10px 12px;background:rgba(128,128,128,0.07);box-shadow:0 1px 2px rgba(0,0,0,0.2);min-width:0;}',
	'.gpon-mt-lbl>span:first-child{font-size:12px;font-weight:600;opacity:0.8;}',
	'.gpon-mt-val{display:flex;align-items:baseline;gap:5px;line-height:1.1;margin-top:2px;}',
	'.gpon-mt-num{font-size:28px;font-weight:700;}',
	'.gpon-mt-unit{font-size:12px;font-weight:500;opacity:0.65;}',
	'.gpon-mt-sub{font-size:11px;opacity:0.82;}',
	'.gpon-chips{display:flex;flex-wrap:wrap;gap:6px;}',
	'.gpon-rows{display:grid;grid-template-columns:repeat(auto-fill,minmax(310px,1fr));gap:10px;}',
	'.gpon-row{border-left:5px solid #90A4AE;border-radius:12px;padding:9px 12px;background:rgba(128,128,128,0.07);box-shadow:0 1px 2px rgba(0,0,0,0.2);min-width:0;}',
	'.gpon-row-h{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:3px;}',
	'.gpon-row-name{font-size:12.5px;font-weight:600;opacity:0.92;}',
	'.gpon-row-tools{display:flex;align-items:center;gap:6px;flex:none;}',
	'.gpon-row-val{font-size:13px;line-height:1.45;word-break:break-word;}',
	'.gpon-na{opacity:0.6;font-size:12px;}',
	'.gpon-stats{display:flex;flex-wrap:wrap;gap:6px 18px;}',
	'.gpon-stat{display:flex;flex-direction:column;min-width:64px;}',
	'.gpon-stat small{font-size:10px;text-transform:uppercase;letter-spacing:0.06em;opacity:0.65;}',
	'.gpon-stat span{font-size:18px;}',
	'.gpon-sec-box>summary{font-size:15px;font-weight:600;}',
	'.gpon-sgroups{display:grid;grid-template-columns:repeat(auto-fit,minmax(430px,1fr));gap:2px 26px;}',
	'.gpon-srow{display:grid;grid-template-columns:minmax(158px,1.1fr) minmax(92px,auto) minmax(80px,1.2fr);align-items:center;gap:2px 12px;padding:6px 2px;border-bottom:1px solid rgba(128,128,128,0.18);}',
	'.gpon-srow-lbl{display:flex;align-items:center;gap:6px;font-size:12.5px;font-weight:600;opacity:0.9;}',
	'.gpon-srow-val{display:flex;align-items:baseline;gap:4px;justify-content:flex-end;white-space:nowrap;}',
	'.gpon-srow .gpon-mt-num{font-size:19px;}',
	'.gpon-srow-bar .gpon-gauge{margin:0;}',
	'.gpon-srow .gpon-row-info{grid-column:1 / -1;margin:2px 0 4px 0;}',
	'.gpon-sgroup .gpon-sens-h{margin:8px 0 2px 0;}',
	'.gpon-static{border-radius:12px;overflow:hidden;box-shadow:0 1px 2px rgba(0,0,0,0.2);}',
	'.gpon-static .gpon-row{display:grid;grid-template-columns:minmax(200px,0.7fr) minmax(0,2.3fr) auto;align-items:center;gap:2px 14px;border-left-width:4px;border-radius:0;box-shadow:none;padding:6px 12px;margin:0;border-bottom:1px solid rgba(128,128,128,0.18);}',
	'.gpon-static .gpon-row:nth-child(even){background:rgba(128,128,128,0.11);}',
	'.gpon-static .gpon-row-h{display:contents;}',
	'.gpon-static .gpon-row-name{grid-column:1;grid-row:1;}',
	'.gpon-static .gpon-row-tools{grid-column:3;grid-row:1;}',
	'.gpon-static .gpon-row>*:not(.gpon-row-h):not(.gpon-row-info){grid-column:2;grid-row:1;}',
	'.gpon-static .gpon-row-info{grid-column:1 / -1;grid-row:2;}',
	'@media (max-width:760px){.gpon-sgroups{grid-template-columns:minmax(0,1fr);}.gpon-static .gpon-row{grid-template-columns:minmax(0,1fr) auto;}.gpon-static .gpon-row>*:not(.gpon-row-h):not(.gpon-row-info){grid-column:1 / -1;grid-row:2;}.gpon-static .gpon-row-info{grid-row:3;}}',
	'@media (max-width:1300px){.gpon-hero-grid{grid-template-columns:repeat(2,minmax(0,1fr));}.gpon-mt-grid{grid-template-columns:repeat(3,minmax(0,1fr));}}',
	'@media (max-width:760px){.gpon-mt-grid{grid-template-columns:repeat(2,minmax(0,1fr));}.gpon-hero-num{font-size:26px;}.gpon-addr-ip{font-size:24px;}.gpon-hero-addr{grid-column:span 2;}}',

	'.gpon-kpi-card{border:1px solid rgba(128,128,128,0.28);border-radius:7px;padding:8px 10px;background:rgba(128,128,128,0.05);min-width:0;display:flex;flex-direction:column;gap:3px;}',
	'.gpon-sec-grid{display:grid;grid-template-columns:minmax(0,1fr);gap:10px;}',
	'.gpon-sec-box{margin:0;border:1px solid rgba(128,128,128,0.24);border-radius:7px;padding:6px 9px;background:rgba(128,128,128,0.02);min-width:0;}',
	'.gpon-sec-box>summary{cursor:pointer;font-size:13.5px;font-weight:700;padding:3px 2px;list-style-position:inside;-webkit-user-select:none;user-select:none;}',
	'.gpon-sec-box>summary::-webkit-details-marker{margin-right:5px;}',
	'.gpon-tbl-wrap{width:100%;overflow-x:auto;-webkit-overflow-scrolling:touch;}',
	'.gpon-ov-hidden{display:none !important;}',
	'#maincontent .cbi-section{margin-bottom:10px;}',
	'#maincontent .table .td,#maincontent .table .th{padding:5px 7px;}',
	'@media (min-width:1600px){.gpon-sec-grid{grid-template-columns:repeat(2,minmax(0,1fr));}.gpon-sec-wide{grid-column:1 / -1;}}',
	'@media (max-width:1100px){.gpon-kpi-grid{grid-template-columns:repeat(2,minmax(0,1fr));}}',
	'@media (max-width:1099px){.gpon-host-grid{grid-template-columns:minmax(0,1fr);}}',
	'@media (max-width:639px){',
	'  .gpon-kpi-grid{grid-template-columns:minmax(0,1fr);}',
	'  .gpon-spec-tbl .table-titles{display:none;}',
	'  .gpon-spec-tbl .tr{display:block;border-bottom:1px solid rgba(128,128,128,0.22);padding:5px 0;}',
	'  .gpon-spec-tbl .td{display:block;width:100% !important;padding:2px 4px !important;border:none !important;}',
	'  .gpon-ov-search{width:100%;}',
	'}'
].join('');

function ensureStyles() {
	try {
		if (typeof document === 'undefined' || !document || !document.head ||
		    typeof document.getElementById !== 'function' ||
		    typeof document.createElement !== 'function')
			return;
		if (document.getElementById('gpon-ov-css'))
			return;
		var st = document.createElement('style');
		st.id = 'gpon-ov-css';
		st.textContent = CSS_TEXT;
		document.head.appendChild(st);
	} catch (e) { /* headless test env */ }
}

function viewportLabel() {
	try {
		var w = (typeof window !== 'undefined' && window && window.innerWidth) ? window.innerWidth : 0;
		if (!w) return 'Desktop';
		if (w >= 1600) return 'Ultrawide ' + w + 'px (2-col Bento)';
		if (w >= 1024) return 'Desktop ' + w + 'px (4-col KPI)';
		if (w >= 640) return 'Tablet ' + w + 'px (2-col KPI)';
		return 'Mobile ' + w + 'px (Compact)';
	} catch (e) {
		return 'Desktop';
	}
}

function readOpenPref(secId, defOpen) {
	try {
		if (typeof window === 'undefined' || !window.localStorage)
			return defOpen !== false;
		var v = window.localStorage.getItem('gpon_ov_open_' + secId);
		if (v === '0') return false;
		if (v === '1') return true;
	} catch (e) {}
	return defOpen !== false;
}

function writeOpenPref(secId, isOpen) {
	try {
		if (typeof window !== 'undefined' && window.localStorage)
			window.localStorage.setItem('gpon_ov_open_' + secId, isOpen ? '1' : '0');
	} catch (e) {}
}

function isDomNode(v) {
	return v != null && typeof v === 'object' && (v.nodeType === 1 || typeof v.tag === 'string');
}

function badge(text, kind) {
	var bg = '#6c757d';
	if (kind === 'ok' || kind === 'safe') bg = '#1e7e34';
	else if (kind === 'warn') bg = '#d97706';
	else if (kind === 'crit' || kind === 'err') bg = '#c9302c';
	else if (kind === 'info') bg = '#0275d8';
	return E('span', {
		'style': 'display:inline-block;padding:2px 7px;border-radius:4px;font-weight:600;' +
			'font-size:11px;line-height:1.4;white-space:nowrap;background:' + bg + ';color:#fff;'
	}, [String(text)]);
}

function ploamKind(p) {
	if (p === 'O5') return 'ok';
	if (p === 'O2' || p === 'O3' || p === 'O4') return 'info';
	if (p === 'O6' || p === 'O7') return 'crit';
	if (!p) return 'muted';
	return 'warn';
}

function dbmNum(mw) {
	if (mw == null || mw <= 0) return null;
	return 10 * Math.log(mw) / Math.LN10;
}

function dbmStr(mw) {
	var v = dbmNum(mw);
	if (v == null) return mw == null ? null : _('no signal');
	return v.toFixed(2) + ' dBm';
}

function yn(b, yesText, noText) {
	if (b == null) return null;
	return b ? (yesText || _('Yes')) : (noText || _('No'));
}

function fmtBytes(n) {
	if (n == null) return '-';
	var u = ['B', 'KiB', 'MiB', 'GiB', 'TiB'];
	var v = Number(n), i = 0;
	while (v >= 1024 && i < u.length - 1) { v /= 1024; i++; }
	return (i === 0 ? String(Math.round(v)) : v.toFixed(2)) + ' ' + u[i];
}

function fmtRateBps(bytesPerSec) {
	if (bytesPerSec == null || bytesPerSec < 0) return null;
	var bps = bytesPerSec * 8;
	if (bps >= 1e9) return (bps / 1e9).toFixed(2) + ' Gbps';
	if (bps >= 1e6) return (bps / 1e6).toFixed(2) + ' Mbps';
	if (bps >= 1e3) return (bps / 1e3).toFixed(1) + ' kbps';
	return Math.round(bps) + ' bps';
}

function fmtDuration(s) {
	if (s == null) return null;
	s = Math.floor(Number(s));
	var d = Math.floor(s / 86400); s %= 86400;
	var h = Math.floor(s / 3600); s %= 3600;
	var m = Math.floor(s / 60); s %= 60;
	var parts = [];
	if (d > 0) parts.push(d + 'd');
	if (h > 0 || d > 0) parts.push(h + 'h');
	parts.push(m + 'm ' + s + 's');
	return parts.join(' ');
}

function infoBox(text) {
	return E('div', {
		'class': 'gpon-row-info',
		'style': 'margin:4px 0 8px 0;padding:6px 10px;border-left:3px solid #0275d8;' +
			'background:rgba(2,117,216,0.06);font-size:12px;line-height:1.45;border-radius:0 4px 4px 0;'
	}, [String(text)]);
}

var STATUS_COL = { safe: '#2e9e4f', ok: '#2e9e4f', warn: '#e0a100', crit: '#d9453d' };

function colorNums(text, kind) {
	var col = (kind === 'muted') ? null : KIND_ACC[kind];
	if (!col) return [String(text)];
	var re = /(?<![\w:.\-])-?\d+(?:\.\d+)?(?![\w:])/g;
	var str = String(text), out = [], last = 0, m;
	while ((m = re.exec(str)) !== null) {
		if (m.index > last) out.push(str.substring(last, m.index));
		out.push(E('span', { 'style': 'color:' + col + ';font-weight:700;' }, [m[0]]));
		last = m.index + m[0].length;
	}
	if (last < str.length) out.push(str.substring(last));
	if (!out.length) out.push(str);
	return out;
}

function numSpan(text, kind) {
	var col = KIND_ACC[kind];
	return E('span', { 'style': (col ? 'color:' + col + ';' : '') + 'font-weight:700;' }, [String(text)]);
}

function valWithStatus(valNode, statusKind, statusLabel) {
	var children = isDomNode(valNode) ? [valNode] : colorNums(String(valNode), statusKind);
	if (statusLabel) {
		children.push(' ');
		children.push(badge(statusLabel, statusKind));
	}
	return E('span', {}, children);
}

function rowTextBlob(parts) {
	return parts.filter(function(p) { return p != null; }).join(' ').toLowerCase();
}

function rowFilterClass(blob) {
	if (!_filterText) return 'tr gpon-filter-row';
	return blob.indexOf(_filterText) >= 0 ? 'tr gpon-filter-row' : 'tr gpon-filter-row gpon-ov-hidden';
}

var KIND_ACC = { safe: '#43A047', ok: '#43A047', warn: '#F9A825', crit: '#E53935', info: '#1E88E5', muted: '#90A4AE', ds: '#1E88E5', us: '#00ACC1', alt: '#8E24AA' };

function tonal(text, kind) {
	var c = KIND_ACC[kind] || KIND_ACC.muted;
	return E('span', { 'class': 'gpon-tchip', 'style': 'color:' + c + ';background:' + c + '22;border:1px solid ' + c + '66;' }, [String(text)]);
}

function infoIcon(infoEl) {
	var ic = E('span', { 'class': 'gpon-i', 'role': 'button', 'tabindex': '0', 'title': _('Info') }, ['i']);
	if (typeof ic.addEventListener === 'function') {
		ic.addEventListener('click', function(ev) {
			if (ev && typeof ev.stopPropagation === 'function') ev.stopPropagation();
			if (ev && typeof ev.preventDefault === 'function') ev.preventDefault();
			infoEl.classList.toggle('open');
		});
	}
	return ic;
}

function statBox(label, node) {
	return E('div', { 'class': 'gpon-stat' }, [E('small', {}, [String(label)]), node]);
}

function specRow(metric, value, statusKind, statusLabel, safeRange, desc) {
	var valCell = value == null ?
		E('em', { 'class': 'gpon-na' }, [_('Not available')]) :
		(isDomNode(value) ? value : E('span', { 'class': 'gpon-row-val' }, colorNums(String(value), statusKind)));
	var searchBlob = rowTextBlob([
		metric,
		isDomNode(value) ? '' : value,
		statusLabel, safeRange, desc
	]);
	var info = E('div', { 'class': 'gpon-row-info' }, [
		E('div', {}, [E('b', {}, [_('Safe range: ')]), String(safeRange || '-')]),
		E('div', {}, [String(desc || '')])
	]);
	var acc = KIND_ACC[statusKind] || KIND_ACC.muted;
	var rowEl = E('div', {
		'class': rowFilterClass(searchBlob).replace(/^tr /, 'gpon-row '),
		'data-filter': searchBlob,
		'style': 'border-left-color:' + acc + ';'
	}, [
		E('div', { 'class': 'gpon-row-h' }, [
			E('span', { 'class': 'gpon-row-name' }, [String(metric)]),
			E('span', { 'class': 'gpon-row-tools' }, [statusLabel ? tonal(statusLabel, statusKind) : E('span', {}, ['']), infoIcon(info)])
		]),
		valCell,
		info
	]);
	rowEl._metric = String(metric);
	return rowEl;
}

var STATIC_PREFIXES = ['SGMII Host Interface', 'ONU-ID, OLT', 'OMCI Control Plane', 'OMCI Policy', 'ONU Driver, Factory', 'PE Microcode Firmware', 'GPE Config', 'Stock 7.5.3', 'Provisioned VLANs', 'Extended VLAN', 'Assigned T-CONTs', 'FEC & GTC DS State', 'Equalisation Delay', 'BOSA dual-loop servo', 'SFP A0h'];

function splitStatic(rows, store) {
	return rows.filter(function(r) {
		var m = r && r._metric ? r._metric : '';
		for (var i = 0; i < STATIC_PREFIXES.length; i++) {
			if (m.indexOf(STATIC_PREFIXES[i]) === 0) { store.push(r); return false; }
		}
		return true;
	});
}

function makeDetailsSection(secId, anchorId, title, infoText, bodyNodes, wide) {
	var isOpen = readOpenPref(secId, secId !== 'sec6');
	var attrs = {
		'id': anchorId,
		'class': 'cbi-section gpon-sec-box' + (wide ? ' gpon-sec-wide' : ''),
		'data-sec-id': secId
	};
	if (isOpen) attrs.open = 'open';
	var infoEl = infoBox(infoText);
	var el = E('details', attrs, [
		E('summary', {}, [String(title), ' ', infoIcon(infoEl)]),
		infoEl
	].concat(bodyNodes));
	if (typeof el.addEventListener === 'function') {
		el.addEventListener('toggle', function() {
			writeOpenPref(secId, !!el.open);
		});
	}
	return el;
}

function section(secId, anchorId, title, infoText, rows, wide) {
	return makeDetailsSection(secId, anchorId, title, infoText, [E('div', { 'class': 'gpon-rows' }, rows)], wide);
}

function kpiCard(label, mainNode, statusKind, statusLabel, safeRange, desc) {
	return E('div', { 'class': 'gpon-kpi-card' }, [
		E('div', { 'style': 'display:flex;justify-content:space-between;align-items:center;gap:6px;' }, [
			E('span', { 'style': 'font-size:11px;text-transform:uppercase;letter-spacing:0.04em;opacity:0.78;font-weight:600;' }, [String(label)]),
			statusLabel ? badge(statusLabel, statusKind) : E('span', {}, [''])
		]),
		E('div', { 'style': 'font-size:15px;font-weight:700;word-break:break-word;' }, [
			isDomNode(mainNode) ? mainNode : String(mainNode)
		]),
		E('div', { 'style': 'font-size:11px;font-weight:600;opacity:0.88;' }, [
			String(_('Safe: ') + safeRange)
		]),
		E('div', { 'style': 'font-size:11px;opacity:0.76;line-height:1.35;' }, [String(desc)])
	]);
}

function miniBar(pct, kind) {
	var w = pct == null ? 0 : Math.max(0, Math.min(100, Math.round(pct)));
	var c = kind === 'crit' ? '#c9302c' : (kind === 'warn' ? '#d97706' : '#1e7e34');
	return E('div', { 'class': 'gpon-mini-bar' }, [
		E('i', { 'style': 'width:' + w + '%;background:' + c + ';' }, [''])
	]);
}

function hostRow(label, bodyNodes, statusKind, statusLabel, filterExtra) {
	var blob = rowTextBlob([label, statusLabel, filterExtra]);
	return E('tr', { 'class': rowFilterClass(blob), 'data-filter': blob }, [
		E('td', { 'class': 'gpon-host-lbl' }, [String(label)]),
		E('td', {}, bodyNodes),
		E('td', { 'class': 'gpon-host-st' }, [statusLabel ? badge(statusLabel, statusKind) : E('span', {}, [''])])
	]);
}

var STOCK_BLOCK_TITLES = {
	'system': true,
	'memory': true,
	'storage': true,
	'port status': true,
	'network': true,
	'dhcp leases': true
};

function syncStockBlocks() {
	try {
		if (typeof document === 'undefined' || !document || typeof document.querySelectorAll !== 'function')
			return;
		var secs = document.querySelectorAll('#maincontent .cbi-section');
		for (var i = 0; i < secs.length; i++) {
			var sec = secs[i];
			if (typeof sec.querySelector === 'function' && sec.querySelector('.gpon-ov-wrap'))
				continue;
			var h3 = typeof sec.querySelector === 'function' ? sec.querySelector('h3') : null;
			if (!h3) continue;
			var titleTxt = '';
			if (h3.firstChild && h3.firstChild.nodeValue != null)
				titleTxt = String(h3.firstChild.nodeValue).trim().toLowerCase();
			else
				titleTxt = String(h3.textContent || '').replace(/\s*(Hide|Show)\s*$/i, '').trim().toLowerCase();
			if (!STOCK_BLOCK_TITLES[titleTxt])
				continue;
			if (_showStockBlocks) {
				if (sec.classList) sec.classList.remove('gpon-stock-hidden');
				var showBtn = sec.querySelector('[data-indicator="poll-status"]');
				if (showBtn && String(showBtn.textContent || '').trim().toLowerCase() === 'show' && typeof showBtn.click === 'function')
					showBtn.click();
			} else {
				if (sec.classList) sec.classList.add('gpon-stock-hidden');
				var hideBtn = sec.querySelector('[data-indicator="poll-status"]');
				if (hideBtn && String(hideBtn.textContent || '').trim().toLowerCase() === 'hide' && typeof hideBtn.click === 'function')
					hideBtn.click();
			}
		}
	} catch (e) {}
}

function computeRates(prev, cur) {
	var r = { valid: false, dt_s: 0, lan_rx_bps: null, lan_tx_bps: null, lan_rx_pps: null, lan_tx_pps: null, gems: {} };
	if (!prev || !cur || cur.timestamp_ms == null || prev.timestamp_ms == null)
		return r;
	var dt = (cur.timestamp_ms - prev.timestamp_ms) / 1000.0;
	if (dt <= 0.1 || dt > 120)
		return r;
	r.valid = true;
	r.dt_s = dt;
	if (prev.lan && cur.lan && prev.lan.rx_bytes != null && cur.lan.rx_bytes != null) {
		var drb = cur.lan.rx_bytes - prev.lan.rx_bytes;
		var dtb = cur.lan.tx_bytes - prev.lan.tx_bytes;
		var drf = cur.lan.rx_frames - prev.lan.rx_frames;
		var dtf = cur.lan.tx_frames - prev.lan.tx_frames;
		if (drb >= 0) r.lan_rx_bps = drb / dt;
		if (dtb >= 0) r.lan_tx_bps = dtb / dt;
		if (drf >= 0) r.lan_rx_pps = drf / dt;
		if (dtf >= 0) r.lan_tx_pps = dtf / dt;
	}
	if (Array.isArray(prev.gems) && Array.isArray(cur.gems)) {
		var pmap = {};
		prev.gems.forEach(function(g) { pmap[g.gpix] = g; });
		cur.gems.forEach(function(g) {
			var pg = pmap[g.gpix];
			if (!pg) return;
			var rb = g.rx_bytes - pg.rx_bytes, tb = g.tx_bytes - pg.tx_bytes;
			r.gems[g.gpix] = {
				rx_bps: rb >= 0 ? rb / dt : null,
				tx_bps: tb >= 0 ? tb / dt : null
			};
		});
	}
	return r;
}

function rangeKind(val, minOk, maxOk, minWarn, maxWarn) {
	if (val == null) return 'muted';
	if (val >= minOk && val <= maxOk) return 'safe';
	if (minWarn != null && maxWarn != null && val >= minWarn && val <= maxWarn) return 'warn';
	return 'crit';
}

function getErr(d, fn) {
	if (!d) return null;
	try { return fn(d); } catch (e) { return null; }
}

function errRow(name, fn, cur, prev, base, warnDelta, critDelta, safeStr, desc) {
	var cv = getErr(cur, fn);
	var pv = getErr(prev, fn);
	var bv = getErr(base, fn);
	var dPoll = (cv != null && pv != null && cv >= pv) ? (cv - pv) : 0;
	var dBase = (cv != null && bv != null && cv >= bv) ? (cv - bv) : (cv != null ? 0 : null);
	var kind = 'safe', st = 'OK (0 new)';
	if (cv == null) {
		kind = 'muted'; st = 'N/A';
	} else if (dPoll > 0 || (dBase != null && dBase >= (critDelta || 1))) {
		if (dPoll >= (critDelta || 1) || (dBase != null && dBase >= (critDelta || 5))) {
			kind = 'crit'; st = 'ACTIVE ERRORS';
		} else if (dPoll >= (warnDelta || 1) || (dBase != null && dBase >= (warnDelta || 1))) {
			kind = 'warn'; st = 'INCREMENTING';
		}
	} else if (cv > 0) {
		kind = 'safe'; st = 'STEADY (0 new)';
	}
	var searchBlob = rowTextBlob([name, safeStr, st, desc]);
	return {
		dPoll: dPoll,
		dBase: dBase || 0,
		cv: cv,
		kind: kind,
		tr: (function() {
			var info = E('div', { 'class': 'gpon-row-info' }, [
				E('div', {}, [E('b', {}, [_('Safe range: ')]), String(safeStr)]),
				E('div', {}, [String(desc)])
			]);
			var acc = KIND_ACC[kind] || KIND_ACC.muted;
			return E('div', { 'class': rowFilterClass(searchBlob).replace(/^tr /, 'gpon-row gpon-erow '), 'data-filter': searchBlob, 'style': 'border-left-color:' + acc + ';' }, [
				E('div', { 'class': 'gpon-row-h' }, [
					E('span', { 'class': 'gpon-row-name' }, [String(name)]),
					E('span', { 'class': 'gpon-row-tools' }, [tonal(st, kind), infoIcon(info)])
				]),
				E('div', { 'class': 'gpon-stats' }, [
					statBox(_('Last poll'), numSpan(cv == null ? '-' : ('+' + dPoll), dPoll > 0 ? kind : 'safe')),
					statBox(_('Since baseline'), numSpan(dBase == null ? '-' : String(dBase), dBase > 0 ? (kind === 'safe' ? 'warn' : kind) : 'safe')),
					statBox(_('Since boot'), numSpan(cv == null ? '-' : String(cv), dPoll > 0 ? kind : (cv > 0 ? 'muted' : 'safe')))
				]),
				info
			]);
		})()
	};
}

function applyClientFilter(root, q) {
	_filterText = String(q || '').trim().toLowerCase();
	if (!root || typeof root.querySelectorAll !== 'function')
		return;
	var rows = root.querySelectorAll('.gpon-filter-row');
	for (var i = 0; i < rows.length; i++) {
		var r = rows[i];
		var blob = r.getAttribute('data-filter') || '';
		if (!_filterText || blob.indexOf(_filterText) >= 0)
			r.classList.remove('gpon-ov-hidden');
		else
			r.classList.add('gpon-ov-hidden');
	}
}

function setAllDetails(root, openState) {
	if (!root || typeof root.querySelectorAll !== 'function')
		return;
	var ds = root.querySelectorAll('details.gpon-sec-box');
	for (var i = 0; i < ds.length; i++) {
		ds[i].open = !!openState;
		var sid = ds[i].getAttribute('data-sec-id');
		if (sid) writeOpenPref(sid, !!openState);
	}
}

function buildView(d, sysInfo, board, prev, base, rates, callbacks) {
	d = d || {};
	sysInfo = sysInfo || {};
	board = board || {};
	rates = rates || { valid: false, gems: {} };
	callbacks = callbacks || {};
	ensureStyles();

	var nodes = [];
	var om = d.omcid || {};
	var ho = d.host_overview || {};
	var g = d.gtc || null;
	var lan = d.lan || null;
	var sddm = d.sfp_ddm || null;
	var a0 = d.sfp_a0 || null;
	var hw = d.gpe_hw || null;
	var mp = d.microcode_parity || null;
	var gr = d.gtc_regs || null;
	var bhw = d.bosa_hw || null;
	var dh = d.driver_health || null;
	var mon = d.monit || null;
	var igmp = d.igmp || null;
	var sys = d.sys || null;
	var si = d.system_info || {};

	if (d.error)
		nodes.push(E('div', { 'class': 'alert-message warning' }, [String(d.error)]));
	else if (!d.onu_dev || !d.optic_dev)
		nodes.push(E('div', { 'class': 'alert-message warning' },
			[_('Could not open /dev/onu0 or /dev/optic0. Verify GPON kernel modules are loaded.')]));

	/* Build error matrix first so Top Executive KPIs summarize exact live health */
	var errDefs = [
		['GTC BIP-8 Errors (FEC/Line)', function(x) { return x.gtc ? x.gtc.bip_errors : null; }, 5, 25, '0/min new (steady)', 'Optical bit-interleaved parity errors per 125 us GPON frame. Non-zero boot count from O1->O5 ranging is normal; active growth indicates fiber attenuation or dirty SC/APC ferrule.', 'line'],
		['HEC Uncorrectable Cells', function(x) { return x.gtc ? x.gtc.hec_uncorr : null; }, 1, 5, '0/min new', 'GEM header errors beyond 2-bit correction. Each drops one GEM frame cleanly into RX GEM Dropped.', 'dup'],
		['HEC Correctable Cells', function(x) { return x.gtc ? x.gtc.hec_corr : null; }, 10, 100, '0/min new', 'Single-bit GEM header errors corrected automatically in GTC silicon without packet loss.', 'corr'],
		['BWMap Uncorrectable / Corr', function(x) { return x.gtc ? ((x.gtc.bwmap_uncorr || 0) + (x.gtc.bwmap_corr || 0)) : null; }, 1, 5, '0/min new', 'Upstream OLT bandwidth-map grant decode errors. Active increments can miss TX slots.', 'loss'],
		['FEC Words Uncorrectable', function(x) { return x.gtc ? x.gtc.fec_words_uncorr : null; }, 1, 3, '0', 'RS(255,239) FEC blocks with uncorrectable errors (when OLT enables DS FEC).', 'loss'],
		['GTC RX GEM Frames Dropped', function(x) { return x.gtc ? x.gtc.rx_gem_dropped : null; }, 1, 5, '0/min new', 'Downstream GEM frames discarded at GTC parser before reaching GPE.', 'loss'],
		['OMCI GTC / Driver Drops', function(x) { return (x.gtc || x.driver_health) ? ((x.gtc ? (x.gtc.omci_drop || 0) : 0) + (x.driver_health ? (x.driver_health.omci_ds_drop || 0) : 0)) : null; }, 1, 2, '0', 'Dropped OMCI management frames between OLT, GTC, and omcid-libre.', 'loss'],
		['DBA Allocations Lost', function(x) { return x.gtc ? x.gtc.allocations_lost : null; }, 1, 3, '0', 'Missed T-CONT DBA upstream transmission grants.', 'loss'],
		['UNI LAN RX FCS + MAC Errors', function(x) { return x.lan ? ((x.lan.rx_fcs_err || 0) + (x.lan.rx_mac_err || 0)) : null; }, 1, 2, '0', 'Ethernet CRC/FCS or MAC framing errors on 2.5G SGMII media-converter link.', 'loss'],
		['UNI LAN Ovr/Und/Ovf + TX Drop', function(x) { return x.lan ? ((x.lan.rx_oversize || 0) + (x.lan.rx_undersize || 0) + (x.lan.rx_overflow || 0) + (x.lan.tx_drop || 0) + (x.lan.tx_mac_err || 0)) : null; }, 1, 2, '0', 'EIM/UNI MTU violations, FIFO overflows, or host TX drops on port 3.', 'loss'],
		['lct0 CPU Netdev Errors', function(x) { return x.lct0 ? ((x.lct0.rx_errors || 0) + (x.lct0.tx_errors || 0)) : null; }, 1, 2, '0', 'Linux management interface packet errors.', 'loss'],
		['ONU & Optic NFC FIFO Lost', function(x) { return x.driver_health ? ((x.driver_health.nfc_fifo_lost || 0) + (x.driver_health.optic_fifo_lost || 0)) : null; }, 1, 2, '0', 'Dropped kernel driver notification events (PLOAM/OMCI/Optic IRQs).', 'loss']
	];
	var errRows = [];
	var lossPoll = 0, lossBase = 0, lossBoot = 0;
	var bipPoll = 0, bipBase = 0;
	errDefs.forEach(function(def) {
		var er = errRow(def[0], def[1], d, prev, base, def[2], def[3], def[4], def[5]);
		errRows.push(er.tr);
		var cat = def[6];
		if (cat === 'loss') {
			lossPoll += er.dPoll;
			lossBase += er.dBase;
			if (er.cv != null) lossBoot += er.cv;
		} else if (cat === 'line') {
			bipPoll += er.dPoll;
			bipBase += er.dBase;
		}
	});

	/* Top Executive Status Bar + Client-Side Controls */
	var overallKind = (d.ploam === 'O5' && !d.loss_of_signal && !d.loss_of_lock && d.tx_lockout === false && lossPoll === 0 && bipPoll < 5 && (!mon || mon.health === 'ok')) ? 'safe' : 'warn';
	if (d.tx_lockout || d.loss_of_signal || (mon && mon.health === 'critical')) overallKind = 'crit';
	var overallLabel = overallKind === 'safe' ? _('HEALTHY (O5 + SAFE)') : (overallKind === 'crit' ? _('ATTENTION REQUIRED') : _('DEGRADED / CHECK'));

	var resetBtn = E('button', { 'class': 'cbi-button cbi-button-action' }, [_('Zero Error Baseline')]);
	if (typeof resetBtn.addEventListener === 'function') {
		resetBtn.addEventListener('click', function() {
			if (typeof callbacks.onResetBaseline === 'function') callbacks.onResetBaseline();
		});
	}

	var pauseBtn = E('button', { 'class': 'cbi-button' }, [_paused ? _('Resume Poll UI') : _('Pause Poll UI')]);
	if (typeof pauseBtn.addEventListener === 'function') {
		pauseBtn.addEventListener('click', function() {
			_paused = !_paused;
			pauseBtn.textContent = _paused ? _('Resume Poll UI') : _('Pause Poll UI');
		});
	}

	var rootWrap = null;

	var searchInput = E('input', {
		'type': 'search',
		'class': 'gpon-ov-search',
		'placeholder': _('Filter metrics (instant client search)...'),
		'value': _filterText
	});
	if (typeof searchInput.addEventListener === 'function') {
		searchInput.addEventListener('input', function() {
			applyClientFilter(rootWrap, searchInput.value);
		});
	}

	var expandBtn = E('button', { 'class': 'cbi-button' }, [_('Expand All')]);
	var collapseBtn = E('button', { 'class': 'cbi-button' }, [_('Collapse All')]);
	var stockBtn = E('button', { 'class': 'cbi-button' }, [_showStockBlocks ? _('Hide Stock Blocks') : _('Stock Blocks')]);
	if (typeof expandBtn.addEventListener === 'function') {
		expandBtn.addEventListener('click', function() { setAllDetails(rootWrap, true); });
	}
	if (typeof collapseBtn.addEventListener === 'function') {
		collapseBtn.addEventListener('click', function() { setAllDetails(rootWrap, false); });
	}
	if (typeof stockBtn.addEventListener === 'function') {
		stockBtn.addEventListener('click', function() {
			_showStockBlocks = !_showStockBlocks;
			stockBtn.textContent = _showStockBlocks ? _('Hide Stock Blocks') : _('Stock Blocks');
			syncStockBlocks();
		});
	}

	/* ===== TOP: status, address, link, speed up/down, data in/out, errors, system ===== */
	var HC = KIND_ACC;
	function nfix(v, n) { return v == null || isNaN(v) ? '-' : Number(v).toFixed(n); }
	function gauge(val, min, max, zones) {
		var stops = [], prev = min;
		zones.forEach(function(z) {
			var a = Math.max(0, Math.min(100, ((prev - min) / (max - min)) * 100));
			var b = Math.max(0, Math.min(100, ((z[0] - min) / (max - min)) * 100));
			stops.push(z[1] + ' ' + a.toFixed(1) + '%', z[1] + ' ' + b.toFixed(1) + '%');
			prev = z[0];
		});
		var pct = val == null ? null : Math.max(0, Math.min(100, ((val - min) / (max - min)) * 100));
		return E('div', { 'class': 'gpon-gauge', 'style': 'background:linear-gradient(to right,' + stops.join(',') + ');' },
			pct == null ? [] : [E('i', { 'class': 'gpon-gauge-mark', 'style': 'left:' + pct.toFixed(1) + '%;' }, [''])]);
	}
	function fbar(pct, colour, text) {
		var w = pct == null ? 0 : Math.max(0, Math.min(100, Math.round(pct)));
		return E('div', { 'class': 'gpon-fbar' }, [
			E('i', { 'style': 'width:' + w + '%;background:' + colour + ';' }, ['']),
			E('span', {}, [String(text)])
		]);
	}
	function infoLines(txt) {
		return E('div', { 'class': 'gpon-row-info' }, String(txt || '').split(' | ').map(function(t) { return E('div', {}, [t]); }));
	}
	function heroTile(label, num, unit, kind, barNode, detail, extraCls, faceNode) {
		var info = infoLines(detail);
		return E('div', { 'class': 'gpon-hero-tile' + (extraCls ? ' ' + extraCls : '') }, [
			E('div', { 'class': 'gpon-hero-lbl' }, [E('span', {}, [String(label)]), infoIcon(info)]),
			E('div', { 'class': 'gpon-hero-big' }, [
				E('span', { 'class': 'gpon-hero-num', 'style': 'color:' + (HC[kind] || HC.muted) + ';' }, [String(num)]),
				unit ? E('span', { 'class': 'gpon-hero-unit' }, [String(unit)]) : E('span', {}, [''])
			]),
			barNode,
			faceNode || E('span', {}, ['']),
			info
		]);
	}
	function chip(text, kind) {
		return E('span', { 'class': 'gpon-chip', 'style': 'background:' + (HC[kind] || HC.muted) + ';' }, [String(text)]);
	}
	function ratePart(bps) {
		if (bps == null) return ['-', ''];
		var b = bps * 8;
		if (b >= 1e9) return [(b / 1e9).toFixed(2), 'Gbps'];
		if (b >= 1e6) return [(b / 1e6).toFixed(1), 'Mbps'];
		if (b >= 1e3) return [(b / 1e3).toFixed(0), 'kbps'];
		return [String(Math.round(b)), 'bps'];
	}
	var hLink = lan && lan.link ? lan.link : null;
	var hLinkUp = d.sgmii_carrier === true || (hLink && hLink !== 'Down' && hLink !== 'Off');
	var hLinkMbps = hLink ? parseInt(hLink, 10) : null;
	var hCap = (hLinkMbps && hLinkMbps > 0) ? hLinkMbps * 1e6 / 8 : 312500000;
	var hDsB = rates.valid ? rates.lan_tx_bps : null, hUsB = rates.valid ? rates.lan_rx_bps : null;
	function ratePct(b) { return b == null ? 0 : Math.max(b > 0 ? 2 : 0, Math.sqrt(b / hCap) * 100); }
	var hBoot = function(fn) { var v = getErr(d, fn); return v == null ? '-' : String(v); };
	var hErrKind = lossPoll > 0 ? 'crit' : ((bipPoll >= 5 || lossBase > 0) ? 'warn' : 'safe');
	var hErrNum = lossPoll > 0 ? ('+' + lossPoll) : (lossBase > 0 ? ('+' + lossBase) : '0');
	var hRam = (sys && sys.mem_total_kb) ? Math.round(((sys.mem_total_kb - (sys.mem_avail_kb || sys.mem_free_kb || 0)) * 100) / sys.mem_total_kb) : null;
	var hRoot = sysInfo.root || null;
	var hRootPct = (hRoot && hRoot.total) ? Math.round((hRoot.used * 100) / hRoot.total) : null;
	var hUp = sysInfo.uptime != null ? sysInfo.uptime : (sys ? sys.uptime_s : null);
	var hLoad = sys && sys.load1 != null ? sys.load1 : null;
	var hSysKind = ((hRam != null && hRam >= 90) || (hLoad != null && hLoad >= 2)) ? 'warn' : 'safe';
	var hUpTxt = hUp != null ? fmtDuration(hUp).replace(/ \d+m \d+s$/, '') : '-';
	var hVerdict = overallKind === 'safe' ?
		_('ONLINE: registered on OLT, laser safe, no new errors') :
		(overallKind === 'crit' ? _('ATTENTION: link or laser problem') : _('CHECK: online, but something needs a look'));
	var ploamN = d.ploam && /^O[0-9]$/.test(d.ploam) ? parseInt(d.ploam.charAt(1), 10) : 0;
	var segs = [];
	for (var si2 = 1; si2 <= 5; si2++)
		segs.push(E('i', { 'class': 'gpon-seg', 'style': 'background:' + (si2 <= ploamN ? (ploamN === 5 ? HC.safe : HC.info) : 'rgba(128,128,128,0.25)') + ';' }, ['']));
	var vlanChips = (Array.isArray(d.vlans) ? d.vlans : []).map(function(v, i) { return chip('VLAN ' + v, i === 0 ? 'info' : 'alt'); });
	var addrUp = !!(d.lct0_ip && d.sgmii_carrier && d.lct0 && d.lct0.operstate === 'up');
	var addrInfo = infoLines('MAC ' + (d.lct0_mac || '-') + (ho.lan_gw ? ' | Gateway ' + ho.lan_gw : '') + (ho.lan_dns ? ' | DNS ' + ho.lan_dns : '') + ' | T-CONT ' + (Array.isArray(d.tconts) && d.tconts.length ? d.tconts.map(function(t) { return t.alloc_id; }).join(',') : '-') + ' | GEMs ' + (Array.isArray(d.gems) ? d.gems.length : 0) + (d.lct0 ? ' | lct0 ' + d.lct0.operstate : ''));
	var addrKids = [
		E('div', { 'class': 'gpon-hero-lbl' }, [E('span', {}, [_('WAN / management address (lct0)')]), infoIcon(addrInfo)]),
		E('div', { 'class': 'gpon-addr-ip', 'style': 'color:' + (addrUp ? HC.safe : HC.crit) + ';' }, [d.lct0_ip || _('no address')]),
		E('div', { 'class': 'gpon-addr-row' }, [chip(addrUp ? 'UP' : 'DOWN', addrUp ? 'safe' : 'crit')].concat(vlanChips)),
		addrInfo
	];
	var dsP = ratePart(hDsB), usP = ratePart(hUsB);
	var gemDsBytes = g ? g.rx_gem_bytes : null, gemUsBytes = g ? g.tx_gem_bytes : null;

	var heroRoot = null;
	var detBtn = E('button', { 'class': 'cbi-button gpon-detbtn' }, [readOpenPref('info_all', false) ? _('Hide info') : _('Show all info')]);
	if (typeof detBtn.addEventListener === 'function') {
		detBtn.addEventListener('click', function() {
			var on = rootWrap.classList.toggle('gpon-info-all');
			writeOpenPref('info_all', !!on);
			detBtn.textContent = on ? _('Hide info') : _('Show all info');
		});
	}
	var heroKids = [
		E('div', { 'class': 'gpon-hero-verdict', 'style': 'background:' + (HC[overallKind] || HC.muted) + ';' }, [
			E('span', {}, [hVerdict]),
			E('span', {}, [E('small', {}, [(si.model || board.model || 'Nokia G-010S-P') + ' | ' + (si.release || 'OpenWrt') + ' | PE v' + (d.pe_fw_version || '?')]), detBtn])
		]),
		E('div', { 'class': 'gpon-hero-grid' }, [
			E('div', { 'class': 'gpon-hero-tile gpon-hero-addr' }, addrKids),
			heroTile(_('PON link'), d.ploam === 'O5' ? _('ONLINE') : (d.ploam || 'O?'), '', ploamKind(d.ploam) === 'ok' ? 'safe' : ploamKind(d.ploam),
				E('div', { 'class': 'gpon-segs' }, segs),
				(PLOAM[d.ploam] || '') + ' | ONU-ID ' + (d.onu_id != null ? d.onu_id : '-') + ' | ' + (g && g.last_change_s != null ? (_('stable ') + fmtDuration(g.last_change_s)) : _('booting')) + ' | OLT ' + (om.olt_vendor || '-') + ' | ODN class ' + (g && g.odn_class ? g.odn_class : '-') + ' | PON-ID ' + (g && g.pon_id ? g.pon_id : '-')),
			heroTile(_('Host link'), hLinkMbps ? (hLinkMbps >= 1000 ? (hLinkMbps / 1000).toString() : hLinkMbps.toString()) : (hLinkUp ? _('Up') : _('Down')), hLinkMbps ? (hLinkMbps >= 1000 ? 'Gbps' : 'Mbps') : '', hLinkUp ? 'safe' : 'crit',
				E('div', { 'class': 'gpon-gauge', 'style': 'background:' + (hLinkUp ? HC.safe : HC.crit) + ';' }, []),
				(lan && lan.mode ? lan.mode : 'SGMII') + ' | ' + (lan && lan.duplex ? lan.duplex + ' duplex' : '') + ' | MTU ' + (hw && hw.max_frame_size != null ? hw.max_frame_size : '-') + ' | UNI port ' + (lan && lan.port != null ? lan.port : '-')),
			heroTile(_('Download \u25bc'), dsP[0], dsP[1], 'ds',
				fbar(ratePct(hDsB), HC.ds, ''),
				'Live speed toward your router (UNI egress) | ' + (rates.valid && rates.lan_tx_pps != null ? rates.lan_tx_pps.toFixed(0) + ' pps | ' : '') + (lan ? 'Total ' + (lan.tx_frames != null ? lan.tx_frames : '-') + ' frames | ' : '') + 'PON GEM RX ' + (gemDsBytes != null ? fmtBytes(gemDsBytes) : '-') + ' (' + (g && g.rx_gem_frames != null ? g.rx_gem_frames + ' frames' : '-') + ', dropped ' + (g && g.rx_gem_dropped != null ? g.rx_gem_dropped : '-') + ') | bar uses sqrt scale of link capacity',
				'', E('div', { 'class': 'gpon-total' }, [E('small', {}, [_('Data in')]), E('b', {}, [lan && lan.tx_bytes != null ? fmtBytes(lan.tx_bytes) : '-'])])),
			heroTile(_('Upload \u25b2'), usP[0], usP[1], 'us',
				fbar(ratePct(hUsB), HC.us, ''),
				'Live speed from your router (UNI ingress) | ' + (rates.valid && rates.lan_rx_pps != null ? rates.lan_rx_pps.toFixed(0) + ' pps | ' : '') + (lan ? 'Total ' + (lan.rx_frames != null ? lan.rx_frames : '-') + ' frames | ' : '') + 'PON GEM TX ' + (gemUsBytes != null ? fmtBytes(gemUsBytes) : '-') + ' (' + (g && g.tx_gem_frames != null ? g.tx_gem_frames + ' frames' : '-') + ') | bar uses sqrt scale of link capacity',
				'', E('div', { 'class': 'gpon-total' }, [E('small', {}, [_('Data out')]), E('b', {}, [lan && lan.rx_bytes != null ? fmtBytes(lan.rx_bytes) : '-'])])),
			heroTile(_('New errors'), hErrNum, '', hErrKind,
				E('div', { 'class': 'gpon-gauge', 'style': 'background:' + HC[hErrKind] + ';' }, []),
				'Since last baseline reset | Since boot (history): BIP ' + hBoot(function(x) { return x.gtc ? x.gtc.bip_errors : null; }) + ' | HEC corr/uncorr ' + hBoot(function(x) { return x.gtc ? x.gtc.hec_corr : null; }) + '/' + hBoot(function(x) { return x.gtc ? x.gtc.hec_uncorr : null; }) + ' | GEM drops ' + hBoot(function(x) { return x.gtc ? x.gtc.rx_gem_dropped : null; })),
			heroTile(_('Uptime'), hUpTxt, '', hSysKind,
				E('div', {}, [
					fbar(hRam, hRam != null && hRam >= 90 ? HC.crit : (hRam != null && hRam >= 80 ? HC.warn : HC.ds), 'RAM ' + (hRam != null ? hRam + '%' : '-')),
					fbar(hRootPct, hRootPct != null && hRootPct >= 90 ? HC.crit : HC.alt, 'FLASH ' + (hRootPct != null ? hRootPct + '%' : '-')),
					fbar(hLoad != null ? Math.min(100, hLoad * 50) : null, hLoad != null && hLoad >= 2 ? HC.crit : HC.safe, 'LOAD ' + (hLoad != null ? hLoad.toFixed(2) : '-'))
				]),
				'Host SoC memory, jffs2 overlay and CPU load')
		])
	];
	heroRoot = E('div', { 'class': 'gpon-hero' }, heroKids);
	nodes.push(heroRoot);

	/* ===== SENSORS: every analog value as a status-coloured number + zone gauge ===== */
	var GZ = HC;
	function mt(label, valTxt, unit, kind, gaugeNode, rangeTxt, sub) {
		var info = infoLines((rangeTxt ? rangeTxt : '') + (rangeTxt && sub ? ' | ' : '') + (sub ? sub : ''));
		return E('div', { 'class': 'gpon-srow' }, [
			E('div', { 'class': 'gpon-srow-lbl' }, [E('span', {}, [String(label)]), (rangeTxt || sub) ? infoIcon(info) : E('span', {}, [''])]),
			E('div', { 'class': 'gpon-srow-val' }, [
				E('span', { 'class': 'gpon-mt-num', 'style': 'color:' + (HC[kind] || HC.muted) + ';' }, [String(valTxt)]),
				unit ? E('span', { 'class': 'gpon-mt-unit' }, [String(unit)]) : E('span', {}, [''])
			]),
			E('div', { 'class': 'gpon-srow-bar' }, [gaugeNode === false || !gaugeNode ? E('span', {}, ['']) : gaugeNode]),
			info
		]);
	}
	function pillOk(label, bad, text) {
		return tonal(label + ': ' + (text || (bad == null ? '-' : (bad ? 'ALARM' : 'OK'))), bad == null ? 'muted' : (bad ? 'crit' : 'safe'));
	}
	var sRx = dbmNum(d.rx_mw), sTx = dbmNum(d.tx_mw);
	var sRxK = sRx == null ? 'muted' : rangeKind(sRx, -26.0, -8.0, -28.0, -7.0);
	var sTxK = sTx == null ? 'muted' : rangeKind(sTx, 0.5, 5.0, -1.0, 6.0);
	var sDieK = d.temp_alarm_red ? 'crit' : ((d.temp_alarm_yellow || (d.die_temp_c != null && d.die_temp_c >= 80)) ? 'warn' : (d.die_temp_c == null ? 'muted' : 'safe'));
	var sBosaK = d.bosa_temp_c == null ? 'muted' : (d.bosa_temp_c >= 95 ? 'crit' : (d.bosa_temp_c >= 85 ? 'warn' : 'safe'));
	var sBiasK = d.bias_ma == null ? 'muted' : rangeKind(d.bias_ma, 1.0, 60.0, 0.0, 80.0);
	var sModK = d.mod_lut_ma == null ? 'muted' : rangeKind(d.mod_lut_ma, 5.0, 80.0, 1.0, 100.0);
	var sVapdK = d.vapd_v == null ? 'muted' : rangeKind(d.vapd_v, 15.0, 75.0, 10.0, 80.0);
	var sIthK = (bhw && bhw.ith_ma != null) ? rangeKind(bhw.ith_ma, 3.0, 25.0, 1.0, 35.0) : 'muted';
	var sSeK = (bhw && bhw.se_uw_ma != null) ? rangeKind(bhw.se_uw_ma, 20.0, 250.0, 10.0, 300.0) : 'muted';
	var optTiles = [
		mt(_('RX power (1490 nm)'), sRx == null ? '-' : sRx.toFixed(2), 'dBm', sRxK,
			gauge(sRx, -32, -4, [[-28, GZ.crit], [-26, GZ.warn], [-8, GZ.safe], [-7, GZ.warn], [-4, GZ.crit]]),
			_('safe -26 .. -8 dBm'), nfix(d.rx_mw, 4) + ' mW'),
		mt(_('TX power (1310 nm)'), sTx == null ? '-' : ((sTx >= 0 ? '+' : '') + sTx.toFixed(2)), 'dBm', sTxK,
			gauge(sTx, -3, 8, [[-1, GZ.crit], [0.5, GZ.warn], [5, GZ.safe], [6, GZ.warn], [8, GZ.crit]]),
			_('safe +0.5 .. +5 dBm'), nfix(d.tx_mw, 4) + ' mW'),
		mt(_('Laser bias'), nfix(d.bias_ma, 2), 'mA', sBiasK,
			gauge(d.bias_ma, 0, 100, [[1, GZ.crit], [2, GZ.warn], [60, GZ.safe], [80, GZ.warn], [100, GZ.crit]]),
			_('safe 2 .. 60 mA'), 'LUT ' + nfix(d.bias_lut_ma, 2) + ' mA'),
		mt(_('Laser modulation (LUT)'), nfix(d.mod_lut_ma, 2), 'mA', sModK,
			gauge(d.mod_lut_ma, 0, 100, [[1, GZ.crit], [5, GZ.warn], [80, GZ.safe], [100, GZ.warn]]),
			_('safe 5 .. 80 mA'), ''),
		mt(_('Laser threshold Ith'), bhw ? nfix(bhw.ith_ma, 2) : '-', 'mA', sIthK,
			gauge(bhw ? bhw.ith_ma : null, 0, 40, [[1, GZ.crit], [3, GZ.warn], [25, GZ.safe], [35, GZ.warn], [40, GZ.crit]]),
			_('safe 3 .. 25 mA'), ''),
		mt(_('Slope efficiency SE'), bhw ? nfix(bhw.se_uw_ma, 1) : '-', '\u00b5W/mA', sSeK,
			gauge(bhw ? bhw.se_uw_ma : null, 0, 320, [[10, GZ.crit], [20, GZ.warn], [250, GZ.safe], [300, GZ.warn], [320, GZ.crit]]),
			_('safe 20 .. 250'), ''),
		mt(_('APD bias voltage'), nfix(d.vapd_v, 2), 'V', sVapdK,
			gauge(d.vapd_v, 0, 90, [[10, GZ.crit], [15, GZ.warn], [75, GZ.safe], [80, GZ.warn], [90, GZ.crit]]),
			_('safe 15 .. 75 V'), 'target ' + nfix(d.vapd_target_v, 2) + ' V | ' + (d.vapd_en ? 'enabled' : 'disabled') + ' | sat ' + (d.vapd_sat != null ? d.vapd_sat : '-') + '/250'),
		mt(_('1490 nm RSSI'), nfix(d.rssi1490_mv, 1), 'mV', d.rssi1490_mv == null ? 'muted' : 'info',
			gauge(d.rssi1490_mv, 0, 1200, [[1200, GZ.info]]), _('ADC 0 .. 1200 mV'), nfix(d.rssi1490_ua, 1) + ' \u00b5A'),
		mt(_('1550 nm video'), nfix(d.rssi1550_mv, 1), 'mV', d.rssi1550_mv == null ? 'muted' : 'info',
			gauge(d.rssi1550_mv, 0, 1200, [[1200, GZ.info]]), _('ADC 0 .. 1200 mV'), 'RF ' + nfix(d.rf1550_mv, 1) + ' mV')
	];
	var thermTiles = [
		mt(_('SoC die temperature'), nfix(d.die_temp_c, 1), '\u00b0C', sDieK,
			gauge(d.die_temp_c, 20, 100, [[70, GZ.safe], [80, GZ.warn], [100, GZ.crit]]), _('warn 80 \u00b0C'), ''),
		mt(_('BOSA laser temperature'), nfix(d.bosa_temp_c, 1), '\u00b0C', sBosaK,
			gauge(d.bosa_temp_c, 20, 100, [[85, GZ.safe], [95, GZ.warn], [100, GZ.crit]]), _('warn 85, crit 95 \u00b0C'), '')
	];
	if (sddm) {
		var vccK = (sddm.vcc_v >= 3.13 && sddm.vcc_v <= 3.47) ? 'safe' : 'warn';
		thermTiles.push(mt(_('SFP supply Vcc (host view)'), nfix(sddm.vcc_v, 3), 'V', vccK,
			gauge(sddm.vcc_v, 2.9, 3.7, [[3.0, GZ.crit], [3.13, GZ.warn], [3.47, GZ.safe], [3.6, GZ.warn], [3.7, GZ.crit]]), _('safe 3.13 .. 3.47 V'), ''));
	}
	thermTiles.push(optTiles[8]);
	var alarmChips = [
		pillOk(_('PLL'), d.pll_lock_status == null ? null : !d.pll_lock_status, d.pll_lock_status == null ? null : (d.pll_lock_status ? 'LOCKED' : 'UNLOCKED')),
		pillOk('LOS', d.loss_of_signal == null ? null : !!d.loss_of_signal, null),
		pillOk('LOL', d.loss_of_lock == null ? null : !!d.loss_of_lock, null),
		pillOk(_('Thermal yellow'), d.temp_alarm_yellow == null ? null : !!d.temp_alarm_yellow, null),
		pillOk(_('Thermal red'), d.temp_alarm_red == null ? null : !!d.temp_alarm_red, null),
		pillOk(_('RX overload'), bhw && bhw.rx_overload != null ? !!bhw.rx_overload : null, null),
		pillOk(_('Bias overload'), bhw && bhw.bias_overload != null ? !!bhw.bias_overload : null, null),
		pillOk(_('Mod overload'), bhw && bhw.mod_overload != null ? !!bhw.mod_overload : null, null),
		pillOk(_('Laser overload'), bhw && bhw.laser_overload != null ? !!bhw.laser_overload : null, null),
		pillOk(_('Rogue ONU'), bhw && bhw.rogue_p0 != null ? !!(bhw.rogue_p0 || bhw.rogue_p1) : null, null),
		pillOk(_('TX lockout'), d.tx_lockout == null ? null : !!d.tx_lockout, d.tx_lockout == null ? null : (d.tx_lockout ? 'LOCKED' : 'OFF (live)')),
		pillOk(_('RX / TX switch'), (d.rx_enable == null || d.tx_enable == null) ? null : !(d.rx_enable && d.tx_enable), (d.rx_enable == null || d.tx_enable == null) ? null : ((d.rx_enable ? 'ON' : 'off') + ' / ' + (d.tx_enable ? 'ON' : 'off'))),
		pillOk(_('OMCI line enable'), om.line_enabled == null ? null : !om.line_enabled, om.line_enabled == null ? null : (om.line_enabled ? 'ENABLED' : 'DISABLED')),
		pillOk(_('Optic FSM'), d.optic_state == null ? null : d.optic_state !== 9, d.optic_state == null ? null : ((OPTIC_STATES[d.optic_state] || d.optic_state) + ' (mode ' + (d.mode != null ? d.mode : '-') + ')'))
	];
	if (sddm) {
		alarmChips.push(pillOk(_('DDM alarm'), sddm.alarm_flags !== '0x0000', sddm.alarm_flags));
		alarmChips.push(pillOk(_('DDM warning'), sddm.warning_flags !== '0x0000', sddm.warning_flags));
	}
	var sensKids = [
		E('div', { 'class': 'gpon-sgroups' }, [
			E('div', { 'class': 'gpon-sgroup' }, [E('div', { 'class': 'gpon-sens-h' }, [_('Signal & laser drive')])].concat(optTiles.slice(0, 4))),
			E('div', { 'class': 'gpon-sgroup' }, [E('div', { 'class': 'gpon-sens-h' }, [_('Laser characteristics & receiver')])].concat(optTiles.slice(4, 8))),
			E('div', { 'class': 'gpon-sgroup' }, [E('div', { 'class': 'gpon-sens-h' }, [_('Temperature, supply & video')])].concat(thermTiles))
		]),
		E('div', { 'class': 'gpon-sens-h' }, [_('Safety & alarms (green = OK)')]),
		E('div', { 'class': 'gpon-chips' }, alarmChips)
	];	nodes.push(E('div', { 'class': 'gpon-sens', 'id': 'sec-sensors' }, [E('div', { 'class': 'gpon-sens-title' }, [_('Sensors')])].concat(sensKids)));

	var swdlActive = (om.swdl_policy === 'stage_ack' && om.swdl_remote);
	nodes.push(E('div', { 'class': 'gpon-ov-bar' }, [
		E('div', { 'class': 'gpon-ov-bar-left' }, [
			E('span', { 'style': 'font-size:12px;font-weight:600;' }, [
				String('OMCI ' + (om.mib_profile || '-') +
				       ' | SWDL ' + (om.swdl_policy || 'reject') +
				       (om.swdl_remote ? ('->' + om.swdl_remote) : '') +
				       ' | Poll #' + _pollSeq)
			])
		]),
		E('div', { 'class': 'gpon-ov-bar-right' }, [
			resetBtn,
			pauseBtn
		])
	]));

	function pill(targetId, label) {
		var a = E('a', { 'class': 'gpon-ov-pill', 'href': '#' + targetId }, [label]);
		if (typeof a.addEventListener === 'function') {
			a.addEventListener('click', function(ev) {
				if (ev && typeof ev.preventDefault === 'function') ev.preventDefault();
				try {
					var el = document && typeof document.getElementById === 'function' ? document.getElementById(targetId) : null;
					if (el) {
						el.open = true;
						if (typeof el.scrollIntoView === 'function')
							el.scrollIntoView({ behavior: 'smooth', block: 'start' });
					}
				} catch (e) {}
			});
		}
		return a;
	}

	nodes.push(E('div', { 'class': 'gpon-ov-tools' }, [
		E('div', { 'class': 'gpon-ov-pills' }, [
			pill('sec-link-sw', _('1. Link & OpenWrt')),
			pill('sec-errors', _('2. Errors & GTC')),
			pill('sec-sensors', _('3. Sensors & Optics')),
			pill('sec-microcode', _('4. PE Microcode')),
			pill('sec-dataplane', _('5. Bridge & GEMs')),
			pill('sec-static', _('6. Device info'))
		]),
		E('div', { 'style': 'display:flex;flex-wrap:wrap;gap:6px;align-items:center;' }, [
			searchInput, expandBtn, collapseBtn, stockBtn
		])
	]));

	/* Compact 6-Row Host & Port Summary Grid (replaces tall sparse stock System/Memory/Storage/Port/Network/DHCP blocks) */
	var sgUp = d.sgmii_carrier === true || (lan && lan.link && lan.link !== 'Down' && lan.link !== 'Off');
	var sgMain = (lan && lan.link) ? (lan.link + ' ' + (lan.duplex || '')) : (d.sgmii_carrier ? _('Up') : _('Down'));
	var mtuVal = (hw && hw.max_frame_size != null) ? hw.max_frame_size : null;
	var uniRateStr = rates.valid && rates.lan_rx_bps != null ?
		('DS ▼ ' + fmtRateBps(rates.lan_tx_bps) + ' | US ▲ ' + fmtRateBps(rates.lan_rx_bps)) :
		(lan && lan.tx_bytes != null ? ('DS ▼ ' + fmtBytes(lan.tx_bytes) + ' | US ▲ ' + fmtBytes(lan.rx_bytes)) : _('Waiting'));
	var fcsErr = lan ? (lan.rx_fcs_err || 0) : 0;
	var lanDrop = lan ? (lan.tx_drop || 0) : 0;
	var uniDesc = (lan && lan.port != null ? ('UNI ' + lan.port + ' | ') : '') +
		(lan && lan.rx_frames != null ?
			('Frames: ' + lan.rx_frames + '/' + lan.tx_frames +
			 (rates.valid && rates.lan_rx_pps != null ? ' (' + rates.lan_rx_pps.toFixed(0) + '/' + rates.lan_tx_pps.toFixed(0) + ' pps)' : '') +
			 ' | FCS/Drop: ' + fcsErr + '/' + lanDrop) :
			'SGMII host traffic.');
	var vlansList = Array.isArray(d.vlans) && d.vlans.length ? d.vlans.join(', ') : _('None');

	var hostName = board.hostname || si.hostname || 'G-010S-P';
	var modelStr = board.model || si.model || 'Nokia G-010S-P';
	var socStr = board.system || si.target || 'lantiq/falcon';
	var relStr = (board.release && board.release.description) ? board.release.description : (si.release || 'OpenWrt 25.12.6');
	var kernStr = board.kernel || si.kernel || '';
	var upS = sysInfo.uptime != null ? sysInfo.uptime : (sys ? sys.uptime_s : null);
	var load1 = (Array.isArray(sysInfo.load) && sysInfo.load.length >= 3) ? (sysInfo.load[0] / 65536.0) : (sys ? sys.load1 : null);
	var loadStr = (Array.isArray(sysInfo.load) && sysInfo.load.length >= 3) ?
		sysInfo.load.slice(0, 3).map(function(v) { return (v / 65536.0).toFixed(2); }).join(' / ') :
		(sys ? (sys.load1.toFixed(2) + ' / ' + sys.load5.toFixed(2) + ' / ' + sys.load15.toFixed(2)) : '-');
	var sysSummary = hostName + ' (' + socStr + ') | ' + relStr + (kernStr ? (' / ' + kernStr) : '') +
		' | Up ' + (upS != null ? fmtDuration(upS) : '-') + ' | Load ' + loadStr;
	var sysKind = (load1 != null && load1 >= 2.0) ? 'warn' : 'safe';

	var memObj = sysInfo.memory || null;
	var mTot = memObj && memObj.total ? memObj.total : (sys && sys.mem_total_kb ? sys.mem_total_kb * 1024 : null);
	var mAvail = memObj ? (memObj.available != null ? memObj.available : memObj.free) : (sys ? (sys.mem_avail_kb || sys.mem_free_kb || 0) * 1024 : null);
	var mUsed = (mTot != null && mAvail != null) ? (mTot - mAvail) : null;
	var memPct = (mTot && mUsed != null) ? Math.round((mUsed * 100) / mTot) : null;
	var mCache = memObj && memObj.cached != null ? memObj.cached : null;
	var mBuf = memObj && memObj.buffered != null ? memObj.buffered : null;
	var memSummary = mTot != null ?
		(fmtBytes(mUsed) + ' / ' + fmtBytes(mTot) + ' used | Avail ' + fmtBytes(mAvail) +
		 (mCache != null ? (' | Cache ' + fmtBytes(mCache)) : '') +
		 (mBuf != null ? (' | Buf ' + fmtBytes(mBuf)) : '')) :
		'N/A';
	var memKind = memPct == null ? 'muted' : (memPct >= 90 ? 'crit' : (memPct >= 80 ? 'warn' : 'safe'));

	var rtFs = sysInfo.root || null;
	var tmpFs = sysInfo.tmp || null;
	var stUsedPct = (rtFs && rtFs.total) ? Math.round((rtFs.used * 100) / rtFs.total) : null;
	var stKind = stUsedPct == null ? 'muted' : (stUsedPct >= 90 ? 'crit' : (stUsedPct >= 80 ? 'warn' : 'safe'));
	var stFreeK = rtFs ? (rtFs.avail != null ? rtFs.avail : rtFs.free) : null;
	var stSummary = rtFs && rtFs.total ?
		('/overlay ' + fmtBytes(rtFs.used * 1024) + ' / ' + fmtBytes(rtFs.total * 1024) + ' (' + fmtBytes(stFreeK * 1024) + ' free)' +
		 (tmpFs && tmpFs.total ? (' | /tmp ' + fmtBytes(tmpFs.used * 1024) + ' / ' + fmtBytes(tmpFs.total * 1024)) : '')) :
		'mtd5 JFFS2 overlay active';

	var portSummary = 'lct0 (UNI ' + (lan ? lan.port : 3) + '): ' + sgMain +
		(lan && lan.mode ? (' (' + lan.mode + ')') : '') +
		(mtuVal ? (' MTU ' + mtuVal) : '') + ' | ' + uniRateStr +
		' | ' + (lan && lan.rx_frames != null ? ('F:' + lan.rx_frames + '/' + lan.tx_frames + ' FCS/Drop:' + fcsErr + '/' + lanDrop) : '');

	var ctStr = (ho.conntrack_count != null && ho.conntrack_max != null) ? (ho.conntrack_count + ' / ' + ho.conntrack_max) : '-';
	var netSummary = 'lan (lct0): ' + (d.lct0_ip || '-') +
		(ho.lan_gw ? (' | GW ' + ho.lan_gw) : '') +
		(ho.lan_dns ? (' | DNS ' + ho.lan_dns) : '') +
		' | MAC ' + (d.lct0_mac || '-') +
		' | VLANs: ' + vlansList +
		' | Conntrack: ' + ctStr;
	var netOk = !!(d.lct0_ip && d.sgmii_carrier);

	var dhcpIgn = ho.dhcp_ignore === true;
	var leaseCnt = ho.dhcp_leases_count != null ? ho.dhcp_leases_count : 0;
	var leaseList = Array.isArray(ho.dhcp_leases) && ho.dhcp_leases.length ?
		(' | ' + ho.dhcp_leases.slice(0, 3).map(function(l) { return (l.host ? l.host + '@' : '') + l.ip; }).join(', ') + (leaseCnt > 3 ? ', ...' : '')) : '';
	var dhcpSummary = (dhcpIgn ? 'DHCPv4/v6 Disabled (ONT Bridge)' : 'DHCPv4 Active') +
		' | Active leases: ' + leaseCnt + leaseList;

	var hostLeft = E('div', { 'class': 'gpon-host-card' }, [
		E('table', { 'class': 'gpon-host-tbl' }, [
			hostRow(_('System'), [E('span', {}, [String(sysSummary)])], sysKind, sysKind === 'safe' ? 'HEALTHY' : 'HIGH LOAD', modelStr + ' ' + socStr + ' ' + hostName),
			hostRow(_('Memory'), [E('span', {}, [String(memSummary)]), miniBar(memPct, memKind)], memKind, memPct != null ? (memPct + '% USED') : 'N/A', memSummary),
			hostRow(_('Storage'), [E('span', {}, [String(stSummary)]), miniBar(stUsedPct, stKind)], stKind, stUsedPct != null ? (stUsedPct + '% USED') : 'OK', stSummary)
		])
	]);
	var hostRight = E('div', { 'class': 'gpon-host-card' }, [
		E('table', { 'class': 'gpon-host-tbl' }, [
			hostRow(_('Port Status'), [E('span', {}, [String(portSummary)])], sgUp ? 'safe' : 'crit', sgUp ? '2500M UP' : 'DOWN', portSummary),
			hostRow(_('Network'), [E('span', {}, [String(netSummary)])], netOk ? 'safe' : 'warn', netOk ? 'UP' : 'CHECK', netSummary),
			hostRow(_('DHCP Leases'), [E('span', {}, [String(dhcpSummary)])], dhcpIgn ? 'info' : 'safe', dhcpIgn ? ('OFF (' + leaseCnt + ')') : (leaseCnt + ' ACTIVE'), dhcpSummary)
		])
	]);
	void [hostLeft, hostRight];

	/* 8 Crucial Priority KPI Cards Above the Fold */
	var rxDbm = dbmNum(d.rx_mw);
	var txDbm = dbmNum(d.tx_mw);
	var rxKind = rxDbm == null ? 'muted' : rangeKind(rxDbm, -26.0, -8.0, -28.0, -7.0);
	var rxLabel = rxDbm == null ? _('NO RX') : (rxKind === 'safe' ? 'SAFE' : (rxKind === 'warn' ? 'MARGINAL' : 'OUT OF RANGE'));
	var rxMain = d.rx_mw == null ? _('No signal') : (dbmStr(d.rx_mw) + ' RX / ' + (d.tx_mw != null ? dbmStr(d.tx_mw) : _('off')) + ' TX');
	var rxDesc = 'Bias ' + (d.bias_ma != null ? d.bias_ma.toFixed(2) : '-') + ' mA | ' +
		(d.die_temp_c != null ? ('SoC ' + d.die_temp_c.toFixed(1) + '°C / BOSA ' + (d.bosa_temp_c != null ? d.bosa_temp_c.toFixed(1) : '-') + '°C') : 'Thermals N/A');

	var tKind = (d.temp_alarm_red ? 'crit' : (d.temp_alarm_yellow || (d.die_temp_c != null && d.die_temp_c >= 80)) ? 'warn' : 'safe');
	var tMain = d.die_temp_c == null ? _('N/A') :
		d.die_temp_c.toFixed(1) + ' °C SoC' + (d.bosa_temp_c != null ? ' / ' + d.bosa_temp_c.toFixed(1) + ' °C BOSA' : '');

	var errKpiKind = lossPoll > 0 ? 'crit' : ((bipPoll >= 5 || lossBase > 0) ? 'warn' : 'safe');
	var errKpiLabel = lossPoll > 0 ? ('+' + lossPoll + ' LOSS') : (bipPoll >= 5 ? ('BIP +' + bipPoll) : (lossBoot > 0 ? 'STEADY' : 'CLEAN'));

	var fsqmPct = (hw && hw.fsqm_llt_max) ? Math.round((hw.fsqm_free * 100.0) / hw.fsqm_llt_max) : null;
	var fsqmKind = fsqmPct == null ? 'muted' : (fsqmPct >= 20 ? 'safe' : (fsqmPct >= 10 ? 'warn' : 'crit'));

	var memUsedKb = sys && sys.mem_total_kb ? (sys.mem_total_kb - (sys.mem_avail_kb || sys.mem_free_kb || 0)) : null;
	var kpiMemPct = (sys && sys.mem_total_kb && memUsedKb != null) ? Math.round((memUsedKb * 100) / sys.mem_total_kb) : memPct;

	void (E('div', { 'class': 'gpon-kpi-grid' }, [
		kpiCard(_('1. Link Status (PON & OLT)'),
			(d.ploam || 'O?') + ' - ' + (PLOAM[d.ploam] || _('Unknown')),
			ploamKind(d.ploam), d.ploam || '-', 'O5 (registered)',
			'ONU-ID ' + (d.onu_id != null ? d.onu_id : '-') + ' | OLT: ' + (om.olt_vendor || '-') + ' | ' + (g && g.last_change_s != null ? fmtDuration(g.last_change_s) : 'booting') + ' | PLL/LOL: ' + (d.pll_lock_status && !d.loss_of_lock ? 'LOCKED' : 'CHECK')),
		kpiCard(_('2. Speed & Live Throughput'),
			sgMain + (mtuVal ? (' (MTU ' + mtuVal + ')') : '') + ' | ' + uniRateStr,
			sgUp ? 'safe' : 'crit', sgUp ? '2500M UP' : 'DOWN', '2500M Full, MTU >= 1518',
			(lan && lan.mode ? lan.mode : 'HSGMII') + ' | ' + uniDesc),
		kpiCard(_('3. Sensor Stats (Optics & Temp)'),
			rxMain, rxKind, tKind === 'safe' ? rxLabel : (d.temp_alarm_red ? 'THERM CRIT' : 'TEMP WARN'),
			'RX -27..-8 dBm | Die < 80°C',
			rxDesc + ' | VAPD ' + (d.vapd_v != null ? d.vapd_v.toFixed(1) + 'V' : '-') + ' | DDM ' + (sddm ? sddm.alarm_flags : '-')),
		kpiCard(_('4. Interfaces, IP & VLANs'),
			(d.lct0_ip || '-') + ' (lct0 ' + (d.lct0 ? d.lct0.operstate.toUpperCase() : '-') + ')',
			(d.lct0_ip && d.sgmii_carrier) ? 'safe' : 'warn', 'VLANs: ' + vlansList, 'lct0 UP, VLAN 100/660',
			'MAC ' + (d.lct0_mac || '-') + ' | T-CONT: ' + (Array.isArray(d.tconts) && d.tconts.length ? d.tconts.map(function(t) { return t.alloc_id; }).join(',') : '-') + ' | GEMs: ' + (Array.isArray(d.gems) ? d.gems.length : 0)),
		kpiCard(_('5. OpenWrt SW & Hardware'),
			(si.release || 'OpenWrt 25.12.6') + (si.kernel ? (' | Kernel ' + si.kernel) : ''),
			(d.pe_fw_version === '9.90.6.1' && fsqmKind === 'safe') ? 'safe' : 'info',
			d.pe_fw_version ? ('PE v' + d.pe_fw_version) : 'PE ?',
			'PE v9.90.6.1, FSQM > 15%, Load < 2',
			(si.model || 'Nokia G-010S-P') + ' | FSQM ' + (fsqmPct != null ? fsqmPct + '% free' : '-') + ' | RAM ' + (kpiMemPct != null ? kpiMemPct + '%' : '-') + ' | Up ' + (sys ? fmtDuration(sys.uptime_s) : '-')),
		kpiCard(_('6. Live Errors & Watchdog'),
			'Loss: +' + lossPoll + ' | Base: ' + lossBase + ' | Boot: ' + lossBoot,
			(errKpiKind === 'safe' && (!mon || mon.health === 'ok')) ? 'safe' : errKpiKind,
			mon ? (String(mon.health).toUpperCase() + ' / ' + errKpiLabel) : errKpiLabel,
			'0 loss, monit=OK, 0 faults',
			'BIP \u0394: +' + bipPoll + ' | Watchdog: ' + (mon ? mon.polls : 0) + ' | Faults: ' + (mon && Array.isArray(mon.faults) ? mon.faults.length : 0) + ' | BOSA 6x: ' + (bhw && !bhw.rx_overload && !bhw.bias_overload && !bhw.mod_overload && !bhw.laser_overload ? 'CLEAR' : 'CHECK')),
		kpiCard(_('7. OMCI Policy & SWDL Capture'),
			(om.mib_profile || 'veip').toUpperCase() + ' (' + (om.me_count != null ? om.me_count : '-') + ' MEs) | SWDL: ' + (om.swdl_policy || 'reject') + (om.swdl_remote ? (' -> ' + om.swdl_remote) : ''),
			swdlActive ? 'safe' : 'info',
			swdlActive ? 'CAPTURE ACTIVE' : String(om.swdl_policy || 'REJECT').toUpperCase(),
			'veip, Apply=true, Captured -> VyOS',
			'Captured SWDLs: ' + (om.swdl_count != null ? om.swdl_count : 0) + (om.swdl_last_bytes ? (' (last ' + fmtBytes(om.swdl_last_bytes) + ', CRC ' + (om.swdl_last_crc_ok ? 'OK' : 'ERR') + ')') : '') + ' | LCT: ' + (om.lct_capture_state || '-')),
		kpiCard(_('8. BOSA Servo & Laser Safety'),
			'TX Lockout: ' + (d.tx_lockout ? 'LOCKED' : 'OFF') + ' | ' + tMain,
			(d.tx_lockout === false && bhw && !bhw.rogue_p0 && !bhw.rogue_p1) ? 'safe' : (d.tx_lockout ? 'crit' : 'warn'),
			d.tx_lockout ? 'LOCKED' : 'LIVE TX',
			'Lockout=OFF on live fiber, 6x HW Clear',
			(bhw && bhw.ith_ma != null ? ('Ith ' + bhw.ith_ma.toFixed(2) + 'mA | SE ' + bhw.se_uw_ma.toFixed(1) + 'uW/mA | ') : '') + 'TIA ' + (bhw ? (bhw.tia_gain_ref + '/' + bhw.tia_gain_global) : '-'))
	]));

	/* Responsive Section Grid (Bento 2-col on >=1600px, wide tables span full width) */
	var secGridChildren = [];
	var staticStore = [];

	/* Section 1 (Highest Priority Details): Link, Speed, Interface IP, OpenWrt SW/HW, PON & OMCI */
	var monText = !mon ? 'inactive' : (mon.health ? (String(mon.health).toUpperCase() + ' (polls: ' + (mon.polls || 0) + ', faults: ' + (Array.isArray(mon.faults) ? mon.faults.length : 0) + ')') : 'active');
	var igmpText = !igmp ? 'inactive' : ((igmp.enabled ? 'active' : 'disabled') + ' (' + (igmp.active_groups || 0) + ' groups, ' + (igmp.joins_total || 0) + ' joins, HW err ' + (igmp.hw_errors || 0) + ')');

	var topRows = [
		specRow(_('SGMII Host Interface (lct0 / UNI ' + (lan ? lan.port : 3) + ')'),
			(lan ? (lan.mode + ' | ' + lan.link + ' ' + lan.duplex) : (d.sgmii_carrier ? 'Up' : 'Down')) + (d.lct0_mac ? ' | MAC ' + d.lct0_mac : ''),
			sgUp ? 'safe' : 'crit', sgUp ? '2500M UP' : 'DOWN', '2500M Full (HSGMII)', '2.5G Ethernet SerDes interface linking SFP module to host/VyOS.'),
		specRow(_('UNI Ingress / Egress Traffic'),
			lan && lan.rx_frames != null ? ('US rx: ' + lan.rx_frames + ' frames (' + fmtBytes(lan.rx_bytes) + ')' + (rates.valid && rates.lan_rx_bps != null ? ' [' + fmtRateBps(rates.lan_rx_bps) + ']' : '') + ' | DS tx: ' + lan.tx_frames + ' frames (' + fmtBytes(lan.tx_bytes) + ')' + (rates.valid && rates.lan_tx_bps != null ? ' [' + fmtRateBps(rates.lan_tx_bps) + ']' : '')) : null,
			'info', rates.valid ? 'LIVE' : 'COUNTERS', 'Non-zero traffic under load', 'UNI port 3 upstream ingress and downstream egress Ethernet byte/frame counters.'),
		specRow(_('CPU Mgmt Netdev (lct0)'),
			d.lct0 ? ('State: ' + d.lct0.operstate + ' | RX: ' + d.lct0.rx_packets + ' (' + fmtBytes(d.lct0.rx_bytes) + ', err ' + d.lct0.rx_errors + ') | TX: ' + d.lct0.tx_packets + ' (' + fmtBytes(d.lct0.tx_bytes) + ', err ' + d.lct0.tx_errors + ')') : null,
			(d.lct0 && d.lct0.operstate === 'up' && d.lct0.rx_errors === 0 && d.lct0.tx_errors === 0) ? 'safe' : 'warn', d.lct0 ? d.lct0.operstate.toUpperCase() : '-', 'up, errors=0', 'Linux control-plane interface (lct0) for SSH/LuCI management.'),
		specRow(_('ONU-ID, OLT & PON-ID'),
			'ONU-ID: ' + (d.onu_id != null ? d.onu_id : '-') + ' | OLT: ' + (om.olt_vendor || '-') + ' | ODN Class: ' + (g ? g.odn_class : '-') + ' | PON-ID: ' + (g ? g.pon_id : '-') + (g && g.last_change_s != null ? (' | O5 Age: ' + fmtDuration(g.last_change_s)) : ''),
			d.onu_id != null ? 'safe' : 'muted', om.olt_vendor || '-', 'Assigned ID (0–253)', 'Assigned TC-ID / ONU-ID, OLT vendor, and ODN link class reported in PLOAM/GTC.'),
		specRow(_('OMCI Control Plane & Profile'),
			(om.omcid || '-') + ' | Profile: ' + (om.mib_profile || '-') + ' | Upload: ' + yn(om.upload_done, 'Complete', 'Pending') + ' | MEs: ' + (om.me_count != null ? om.me_count : '-') + ' | Reranges: ' + (om.reranges != null ? om.reranges : 0),
			(om.omcid === 'running' && om.upload_done) ? 'safe' : 'warn', om.mib_profile || '-', 'running, veip, Upload Complete, Reranges=0', 'omcid-libre OMCI stack state, active UNI MIB profile, and OLT MIB upload completion.'),
		specRow(_('OMCI GPE Reconciler'),
			om.gpe_writes != null ? ('Apply: ' + yn(om.gpe_apply, 'OLT-managed', 'Dry-run') + ' | Writes: ' + om.gpe_writes + ' | Ioctls: ' + om.gpe_ioctls + ' | Blocked: ' + om.gpe_blocked + (om.gpe_degraded ? ' [DEGRADED]' : '')) : null,
			(!om.gpe_degraded && om.gpe_blocked === 0) ? 'safe' : 'warn', om.gpe_degraded ? 'DEGRADED' : 'OK', 'Apply=true, Blocked=0, Degraded=false', 'OMCI-to-GPE write throttler (256 writes/60s non-sticky window recovery).'),
		specRow(_('OMCI Policy & LCT Capture'),
			om.swdl_policy != null ? ('SWDL: ' + om.swdl_policy + (om.swdl_remote ? (' -> ' + om.swdl_remote) : ' (local only)') + ' | Captured: ' + (om.swdl_count != null ? om.swdl_count : 0) + (om.swdl_last_bytes ? (' (last ' + fmtBytes(om.swdl_last_bytes) + ', CRC ' + (om.swdl_last_crc_ok ? 'OK' : 'FAIL') + ')') : '') + ' | LCT capture: ' + (om.lct_capture_state || '-') + (om.sip_server ? ' | SIP host: ' + om.sip_server : '')) : null,
			swdlActive ? 'safe' : 'info', swdlActive ? 'STAGE_ACK + STREAM' : (om.swdl_policy || '-').toUpperCase(), 'SWDL=stage_ack -> Router, Capture=applied', 'Streams OLT SWDL payloads & OMCI config mutations off-device (flash never touched); LCT mgmt capture keeps the local management interface reachable.'),
		specRow(_('UNI Frame Size Histogram (US / DS)'),
			lan && lan.rx_buckets ? ['64B', '65-127B', '128-255B', '256-511B', '512-1023B', '1024-1518B', '1519+B'].map(function(lbl, idx) { return lbl + ':' + lan.rx_buckets[idx] + '/' + lan.tx_buckets[idx]; }).join(' ') : null,
			'info', 'HISTOGRAM', 'Frame distribution', 'Ethernet frame size histogram (US/DS) on SGMII port 3.'),
		specRow(_('Watchdog, IGMP Snooping & SyncE'),
			'monit: ' + monText + ' | igmp: ' + igmpText + (d.synce_proc ? (' | synce: ' + d.synce_proc) : ''),
			(!mon || mon.health === 'ok') && (!igmp || (igmp.hw_errors || 0) === 0) ? 'safe' : 'warn', mon && mon.health === 'ok' ? 'ALL OK' : 'CHECK', 'monit=OK, 0 faults, igmp err=0', 'gpon-monit optical/daemon watchdog, hardware IGMP snooper, and SyncE clock status.'),
		specRow(_('ONU Driver, Factory Cal & MTD6'),
			(d.pe_version || '-') + ' | Cal: ' + (d.cal_timestamp || '-') + ' | Factory: ' + (d.factory_mtd || '-'),
			d.cal_timestamp && d.factory_mtd ? 'safe' : 'warn', d.cal_timestamp ? 'CAL PRESENT' : 'MISSING', 'Factory cal + RO mtd6', 'Loaded mod_onu driver build, module optical calibration timestamp, and protected calibration partition.')
	];
	secGridChildren.push(section('sec1', 'sec-link-sw', _('1. Live Link, Traffic & OMCI Status'),
		_('Live counters and states that change while the ONT runs. Fixed configuration and identity are in section 6 at the bottom.'), splitStatic(topRows, staticStore), true));

	/* Section 2: Error Counter Matrix + GTC PHY Details */
	var errHdr = E('tr', { 'class': 'tr table-titles' }, [
		E('th', { 'class': 'th' }, [_('Error Counter')]),
		E('th', { 'class': 'th' }, [_('Last Poll Δ')]),
		E('th', { 'class': 'th' }, [_('Since Baseline')]),
		E('th', { 'class': 'th' }, [_('Boot Total')]),
		E('th', { 'class': 'th' }, [_('Safe Range')]),
		E('th', { 'class': 'th' }, [_('Status')]),
		E('th', { 'class': 'th' }, [_('Description')])
	]);
	var gtcSubRows = [];
	if (g) {
		var eqdKm = g.eqd_ns != null ? ((2.0e8 * (g.eqd_ns * 1e-9)) / 2000.0) : null;
		gtcSubRows.push(specRow(_('FEC & GTC DS State Machine'),
			'DS FEC: ' + yn(g.ds_fec_enable, 'On', 'Off') + ' | US FEC: ' + yn(g.us_fec_enable, 'On', 'Off') + ' | DS FSM: ' + g.ds_state + ' | Superframe: ' + g.ds_sf_state,
			(g.ds_state === 3 && g.ds_sf_state === 3) ? 'safe' : 'warn', (g.ds_state === 3 && g.ds_sf_state === 3) ? 'SYNCED (3/3)' : 'SYNCING', 'DS FSM=3, SF=3', 'Downstream 125us GPON frame & superframe synchronizer state.'));
		gtcSubRows.push(specRow(_('Equalisation Delay (Ranging EQD)'),
			g.eqd_bits != null ? (g.eqd_bits + ' bits (' + (g.eqd_ns / 1000).toFixed(2) + ' us' + (eqdKm != null ? ', eq ~' + eqdKm.toFixed(2) + ' km' : '') + ', ' + (g.ranged_delay_enable ? 'ranged' : 'pre') + ', pre:' + (g.preassigned_delay != null ? g.preassigned_delay : '-') + ', rnd:' + (g.random_delay != null ? g.random_delay : '-') + ')') : null,
			g.ranged_delay_enable ? 'safe' : 'warn', g.ranged_delay_enable ? 'RANGED' : 'UNRANGED', 'Ranged=true, steady EQD', 'TDMA upstream burst timing offset assigned by the OLT during O4 ranging.'));
		gtcSubRows.push(specRow(_('GTC Total GEM Traffic (All Ports)'),
			g.rx_gem_frames != null ? ('RX: ' + g.rx_gem_frames + ' frames (' + fmtBytes(g.rx_gem_bytes) + ', drop ' + g.rx_gem_dropped + ') | TX: ' + g.tx_gem_frames + ' frames (' + fmtBytes(g.tx_gem_bytes) + ') | Grants: ' + g.allocations_total) : null,
			'info', 'ACTIVE', 'Non-zero increasing frames', 'Hardware GTC aggregate GEM frame/byte counts (includes gem_rxbcnt silicon fallback) and T-CONT DBA grant count.'));
	}
	if (gr) {
		gtcSubRows.push(specRow(_('GTC Silicon Registers (/proc/driver/onu/gtc)'),
			'dsstat_1=' + gr.dsstat_1 + ' | usstat=' + gr.usstat + ' | sfcnt=' + gr.sfcnt + ' | berrcnt=' + gr.berrcnt + ' | laser=' + gr.laser + ' | rst_rogue=' + gr.rst_rogue,
			(gr.berrcnt === 0) ? 'safe' : 'warn', gr.berrcnt === 0 ? 'BER=0' : 'BER>0', 'berrcnt=0', 'Live Lantiq Falcon GTC DS/US status, superframe counter, bit error rate, laser & anti-rogue registers.'));
	}
	gtcSubRows = splitStatic(gtcSubRows, staticStore);
	var errBody = [E('div', { 'class': 'gpon-rows' }, errRows)];
	if (gtcSubRows.length) {
		errBody.push(E('div', { 'class': 'gpon-sens-h' }, [_('GTC PHY details')]));
		errBody.push(E('div', { 'class': 'gpon-rows' }, gtcSubRows));
	}
	secGridChildren.push(makeDetailsSection('sec2', 'sec-errors', _('2. Live Error Counters & GTC PHY Diagnostics'),
		_('Distinguishes active live errors (Last Poll Δ / Since Baseline) from historical boot-time O1->O5 fiber plug-in sync counts (Boot Total). Status is OK/STEADY whenever Last Poll Δ = 0; click "Zero Error Baseline" above at any time to track a fresh window.'),
		errBody, true));

	/* Section 3: Sensor Stats (Optical, BOSA Dual-Loop, Laser Safety & SFP DDM) */
	var optRows = [
		specRow(_('Optic FSM State / Mode'),
			d.optic_state == null ? null : (d.optic_state + ' - ' + (OPTIC_STATES[d.optic_state] || '') + ' (mode ' + (d.mode != null ? d.mode : '-') + ')'),
			d.optic_state === 9 ? 'safe' : 'warn', OPTIC_STATES[d.optic_state] || '-', 'State 9 (Run), Mode 2 (BOSA)', 'mod_optic calibration & thermal closed-loop state machine.'),
		specRow(_('1490 nm RX Optical Power'),
			d.rx_mw == null ? null : (d.rx_mw.toFixed(4) + ' mW (' + dbmStr(d.rx_mw) + ')'),
			rxKind, rxLabel, '-27.0 to -8.0 dBm (Class B+)', 'Received OLT 1490nm optical signal at APD photodiode.'),
		specRow(_('1310 nm TX Optical Power'),
			d.tx_mw == null ? null : (d.tx_mw.toFixed(4) + ' mW (' + dbmStr(d.tx_mw) + ')'),
			txDbm == null ? 'muted' : rangeKind(txDbm, -0.5, 5.0, -2.0, 5.5), txDbm != null ? 'SAFE' : '-', '+0.5 to +5.0 dBm (typ ~0–4 dBm)', 'Burst-mode 1310nm laser output computed from SE and live bias/mod currents.'),
		specRow(_('Laser Bias / Modulation (Actual vs LUT)'),
			d.bias_ma == null ? null : ('Bias: ' + d.bias_ma.toFixed(2) + ' mA (LUT ' + (d.bias_lut_ma != null ? d.bias_lut_ma.toFixed(2) : '-') + ' mA) | Mod LUT: ' + (d.mod_lut_ma != null ? d.mod_lut_ma.toFixed(2) : '-') + ' mA'),
			rangeKind(d.bias_ma, 1.0, 60.0, 0.0, 80.0), d.bias_ma <= 60 ? 'SAFE' : 'HIGH', 'Bias 2–60 mA | Mod 5–80 mA', 'Temperature-compensated laser bias & modulation currents driven by dual-loop BOSA.'),
		specRow(_('BOSA Laser Ith & Slope Efficiency (SE)'),
			bhw && bhw.ith_ma != null ? ('Ith: ' + bhw.ith_ma.toFixed(2) + ' mA | SE: ' + bhw.se_uw_ma.toFixed(1) + ' uW/mA') : null,
			'info', 'CALIBRATED', 'Ith 3–25 mA | SE 20–250 uW/mA', 'Factory thermal LUT laser threshold (Ith) and quantum slope efficiency at current BOSA temperature.'),
		specRow(_('BOSA Hardware Safety Alarms (6x)'),
			bhw && bhw.rx_overload != null ? ('RX Ovl: ' + yn(bhw.rx_overload, 'ALM', 'OK') + ' | Bias Ovl: ' + yn(bhw.bias_overload, 'ALM', 'OK') + ' | Mod Ovl: ' + yn(bhw.mod_overload, 'ALM', 'OK') + ' | Laser Ovl: ' + yn(bhw.laser_overload, 'ALM', 'OK') + ' | Rogue P0/P1: ' + yn(bhw.rogue_p0 || bhw.rogue_p1, 'ROGUE', 'OK')) : null,
			(bhw && !bhw.rx_overload && !bhw.bias_overload && !bhw.mod_overload && !bhw.laser_overload && !bhw.rogue_p0 && !bhw.rogue_p1) ? 'safe' : (bhw ? 'crit' : 'muted'),
			(bhw && !bhw.rx_overload && !bhw.bias_overload && !bhw.mod_overload && !bhw.laser_overload && !bhw.rogue_p0 && !bhw.rogue_p1) ? 'ALL CLEAR' : 'FAULT',
			'All 6 OK (false)', 'Hardware laser overcurrent, receiver saturation overload, and interburst rogue-ONT detectors.'),
		specRow(_('MPD Dual-Loop & TIA Gain Monitor'),
			bhw && bhw.tia_gain_ref != null ? ('TIA Gain (ref/glob): ' + bhw.tia_gain_ref + '/' + bhw.tia_gain_global + ' | MPD Sel: ' + bhw.mpd_cal_ref + '/' + bhw.mpd_cal_global + ' | P0 Dref/Dcal: ' + bhw.p0_dref.toFixed(1) + '/' + bhw.p0_dcal.toFixed(1) + ' | P1 Dref/Dcal: ' + bhw.p1_dref.toFixed(1) + '/' + bhw.p1_dcal.toFixed(1)) : null,
			'info', 'LOCKED', 'TIA sel 0–7 | P0/P1 Dcal calibrated', 'MPD photodiode dual-loop servo offsets & gain ratios from /proc/driver/optic/monitor.'),
		specRow(_('SoC Die / BOSA Laser Temperatures'),
			d.temperature_c == null ? null : ('Die: ' + d.temperature_c.toFixed(1) + ' °C | BOSA: ' + (d.bosa_temp_c != null ? d.bosa_temp_c.toFixed(1) + ' °C' : '-')),
			tKind, d.temp_alarm_red ? 'RED' : (d.temp_alarm_yellow ? 'YELLOW' : 'SAFE'), 'Die < 80°C | BOSA < 85°C (Crit 95°C)', 'Internal Falcon SoC die sensor and external BOSA thermistor reading.'),
		specRow(_('Thermal Alarm Flags'),
			d.temp_alarm_yellow == null ? null : ('Yellow Warn: ' + yn(d.temp_alarm_yellow, 'ALARM', 'OK') + ' | Red Crit: ' + yn(d.temp_alarm_red, 'ALARM', 'OK')),
			(!d.temp_alarm_yellow && !d.temp_alarm_red) ? 'safe' : 'crit', (!d.temp_alarm_yellow && !d.temp_alarm_red) ? 'OK' : 'THERMAL', 'Both OK (false)', 'mod_optic hardware thermal protection thresholds.'),
		specRow(_('APD Bias Voltage (VAPD DCDC)'),
			d.vapd_v == null ? null : (d.vapd_v.toFixed(2) + ' V (target ' + (d.vapd_target_v != null ? d.vapd_target_v.toFixed(2) : '-') + ' V, ' + (d.vapd_en ? 'en' : 'dis') + ', sat ' + (d.vapd_sat != null ? d.vapd_sat : '-') + ')'),
			rangeKind(d.vapd_v, 15.0, 75.0, 10.0, 80.0), rangeKind(d.vapd_v, 15.0, 75.0, 10.0, 80.0) === 'safe' ? 'SAFE' : 'CHECK', '15.0–75.0 V (enabled, sat < 250)', 'Boost DC-DC converter biasing the 1490nm APD receiver for optimal sensitivity.'),
		specRow(_('1490nm RSSI & 1550nm Video ADCs'),
			d.rssi1490_mv == null ? null : ('1490: ' + d.rssi1490_mv.toFixed(2) + ' mV / ' + (d.rssi1490_ua != null ? d.rssi1490_ua.toFixed(2) : '-') + ' uA | 1550: ' + (d.rssi1550_mv != null ? d.rssi1550_mv.toFixed(2) : '-') + ' mV / RF ' + (d.rf1550_mv != null ? d.rf1550_mv.toFixed(2) : '-') + ' mV'),
			'info', 'SAMPLED', '0–1200 mV', 'Raw transimpedance ADC channels used by BOSA optical calibration.'),
		specRow(_('SFP A2h DDM (Host Media-Converter View)'),
			sddm ? ('Temp: ' + sddm.temp_c.toFixed(1) + '°C | Vcc: ' + sddm.vcc_v.toFixed(3) + 'V | Bias: ' + sddm.bias_ma.toFixed(2) + 'mA | RX ' + dbmStr(sddm.rx_mw) + ' / TX ' + dbmStr(sddm.tx_mw) + ' | A/W: ' + sddm.alarm_flags + '/' + sddm.warning_flags) : null,
			(sddm && sddm.alarm_flags === '0x0000' && sddm.warning_flags === '0x0000' && sddm.vcc_v >= 3.13 && sddm.vcc_v <= 3.47) ? 'safe' : (sddm ? 'warn' : 'muted'),
			(sddm && sddm.alarm_flags === '0x0000') ? '0x0000 OK' : 'CHECK', 'Vcc 3.13–3.47V, Flags 0x0000/0x0000', 'Real-time I2C SFF-8472 page 0x51 telemetry exposed to the media converter / host.'),
		specRow(_('SFP A0h EEPROM Identity'),
			a0 ? (a0.vendor_name + ' / ' + a0.vendor_partno + ' rev ' + (a0.vendor_rev || '-') + ' | SN: ' + (a0.serial_no || '-') + ' | OUI: ' + a0.vendor_oui + ' | DC: ' + (a0.datecode || '-')) : null,
			a0 && a0.vendor_name ? 'safe' : 'warn', a0 ? a0.vendor_name : '-', 'ALCL / G-010S-P', 'SFF-8472 page 0x50 identity advertised to the SFP host cage.')
	];
	void (section('sec3', 'sec-sensors', _('3. Sensors: Optics, BOSA Dual-Loop, Thermals & SFP DDM'),
		_('Verifies laser optical budget, closed-loop BOSA current calibration, APD boost voltage, hardware overcurrent/rogue alarms, and host-visible SFF-8472 DDM.'), optRows, false));

	/* Section 4: Falcon Microcode, Hardware Tables & Driver Internals */
	var mcRows = [
		specRow(_('PE Microcode Firmware (FIO_GPE_SCE_VERSION_GET)'),
			d.pe_fw_version ? ('v' + d.pe_fw_version + (hw && hw.num_pe != null ? (' | Active PEs: ' + hw.num_pe + ' | SSB: ' + hw.ssb_size + ' segs | DBRu: ' + hw.dbru_mode) : '')) : null,
			d.pe_fw_version === '9.90.6.1' ? 'safe' : 'info', d.pe_fw_version ? ('v' + d.pe_fw_version) : '-', 'v9.90.6.1, 4–6 PEs', 'Proprietary Falcon Packet Engine (SCE) microcode version and hardware engine status.'),
		specRow(_('FSQM Shared Buffer Pool & Arbiter'),
			(hw && hw.fsqm_free != null) ? (hw.fsqm_free + ' / ' + hw.fsqm_llt_max + ' free segments (' + fsqmPct + '% free) | FSQM IRNICR: 0x' + hw.fsqm_irnicr.toString(16) + (hw.gpearb_cntr != null ? ' | GPEARB: 0x' + hw.gpearb_cntr.toString(16) : '')) : null,
			fsqmKind, fsqmPct != null ? (fsqmPct + '% FREE') : '-', '> 15% free, IRNICR=0x0', 'Free Segment Queue Manager (SSB ring buffer) occupancy & packet engine arbiter heartbeat; low free % indicates buffer exhaustion.'),
		specRow(_('GPE Config: Aging, MTU & PDU Limits'),
			hw ? ('Aging: ' + (hw.aging_time != null ? hw.aging_time + 's' : '-') + ' | LAN MTU: ' + (hw.max_frame_size != null ? hw.max_frame_size + ' B' : '-') + ' | ETH max: ' + (hw.pdu_max_eth != null ? hw.pdu_max_eth : '-') + ' B | OMCI max: ' + (hw.pdu_max_omci != null ? hw.pdu_max_omci : '-') + ' B | GEM payload: ' + (hw.gem_payload_max != null ? hw.gem_payload_max : '-') + ' B') : null,
			(hw && hw.aging_time === 300 && hw.max_frame_size >= 2000) ? 'safe' : 'info', (hw && hw.max_frame_size >= 2000) ? 'PARITY OK' : 'CHECK', 'Aging=300s, LAN MTU >= 2000B', 'Hardware MAC learning aging timer (ME 45) and UNI/GPE frame length limits (ME 11).'),
		specRow(_('Stock 7.5.3 Microcode Table Parity (LAN_PORT[3])'),
			mp ? ('q_mark=' + mp.queue_marking_mode + ' | dot1x=' + mp.dot1_xstate + ' | per_vlan_m=' + mp.per_vlan_meter + ' | extv_inc=' + mp.ext_vlan_inc + ' | exc_prof=' + mp.exception_profile + ' | base_q=' + mp.base_queue_index + ' | DS/US GEMs=' + mp.ds_gems + '/' + mp.us_gems + ' | TAGG=' + mp.tagg_filters) : null,
			(mp && mp.queue_marking_mode === 3 && mp.dot1_xstate === 1 && mp.per_vlan_meter === 1) ? 'safe' : 'warn',
			(mp && mp.queue_marking_mode === 3 && mp.dot1_xstate === 1) ? '7.5.3 PARITY' : 'MISMATCH',
			'q_mark=3, dot1x=1, pv_m=1, inc=1', 'Direct COP table verification against reverse-engineered Stock 7.5.3 PE v9.90.6.1 layout.'),
		specRow(_('ONU & Optic Kernel Driver Health'),
			dh ? ('OMCI DS/US: ' + dh.omci_ds + '/' + dh.omci_us + ' (drop ' + dh.omci_ds_drop + ') | Max ioctl: ' + dh.max_ioctl_ms + ' ms | NFC FIFO avail/lost: ' + dh.nfc_fifo_avail + '/' + dh.nfc_fifo_lost + ' | Optic IRQ [IBA/BA/SD/LOS]: ' + dh.bp0iba + '/' + dh.bp0ba + '/' + dh.sigdet + '/' + dh.los_irq) : null,
			(dh && dh.nfc_fifo_lost === 0 && dh.optic_fifo_lost === 0 && dh.omci_ds_drop === 0) ? 'safe' : 'warn',
			(dh && dh.nfc_fifo_lost === 0 && dh.optic_fifo_lost === 0) ? 'NO DROPS' : 'FIFO LOSS',
			'lost=0, omci_drop=0', 'Kernel-to-userspace OMCI/Optic event queue health and BOSA interrupt counters.')
	];
	mcRows = splitStatic(mcRows, staticStore);
	secGridChildren.push(section('sec4', 'sec-microcode', _('4. Falcon Microcode (PE v9.90.6.1), Hardware Tables & Driver Internals'),
		_('Deep microcode & COP silicon telemetry extracted via reverse engineering: SCE PE firmware version, FSQM free buffer pool, GPEARB arbiter, Stock 7.5.3 LAN_PORT[3] bitfields, and kernel driver IRQs.'), mcRows, false));

	/* Section 5: Active GPE Dataplane: T-CONTs, Bridge Ports & Per-GEM Counters */
	var dpRows = [
		specRow(_('Provisioned VLANs / FIDs'),
			vlansList + (d.fid_count != null ? (' (' + d.fid_count + ' FID entries)') : ''),
			Array.isArray(d.vlans) && d.vlans.length ? 'safe' : 'warn', Array.isArray(d.vlans) ? (d.vlans.length + ' VLANs') : '0', '100 (Internet), 660 (VoIP)', 'Active VLAN-to-FID forwarding database entries in GPE.'),
		specRow(_('Extended VLAN (UNI PE Table)'),
			d.ext_vlan ? ('Ingress: ' + (d.ext_vlan.in_en ? 'Enabled (idx ' + d.ext_vlan.in_idx + ')' : 'Disabled') + ' | Egress: ' + (d.ext_vlan.out_en ? 'Enabled (idx ' + d.ext_vlan.out_idx + ')' : 'Disabled') + ' | Rules: ' + d.ext_vlan.rules + ' (discard ' + d.ext_vlan.discard_rules + ')') : null,
			(d.ext_vlan && d.ext_vlan.in_en) ? 'safe' : 'info', (d.ext_vlan && d.ext_vlan.in_en) ? 'ACTIVE' : 'BYPASS', 'Ingress Enabled', 'ME 171 Extended VLAN tagging rules & treatments active on UNI/VEIP.'),
		specRow(_('Assigned T-CONTs'),
			Array.isArray(d.tconts) && d.tconts.length ? d.tconts.map(function(t) { return 'TCONT#' + t.idx + ' -> Alloc-ID ' + t.alloc_id + ' (EPN ' + t.epn + ')'; }).join(' | ') : _('None assigned'),
			Array.isArray(d.tconts) && d.tconts.length ? 'safe' : 'warn', Array.isArray(d.tconts) ? (d.tconts.length + ' ACTIVE') : '0', '>= 1 T-CONT (Airtel 521)', 'Upstream DBA transmission containers bound to TMU egress ports.')
	];
	dpRows = splitStatic(dpRows, staticStore);
	var dpBody = dpRows.length ? [E('div', { 'class': 'gpon-rows' }, dpRows)] : [];

	if (Array.isArray(d.bridge_ports) && d.bridge_ports.length) {
		var prevBp = {};
		if (prev && Array.isArray(prev.bridge_ports)) prev.bridge_ports.forEach(function(b) { prevBp[b.idx] = b; });
		var bpCards = [];
		d.bridge_ports.forEach(function(bp) {
			var tp = (BP_TYPES[bp.tp_type] || ('Type ' + bp.tp_type)) + ' #' + bp.tp_ptr;
			var fl = 'Learning ' + bp.learning_en + ' | Tag filter in/eg ' + bp.tag_f_in + '/' + bp.tag_f_eg + ' | Untag drop in/eg ' + bp.in_untag_drop + '/' + bp.eg_untag_drop;
			var blob = rowTextBlob(['bridge port', bp.idx, tp, fl]);
			var pb = prevBp[bp.idx];
			function discKind(cur, key) {
				if (cur == null || cur === 0) return 'safe';
				return (pb && pb[key] != null && cur > pb[key]) ? 'warn' : 'muted';
			}
			var info = infoLines(fl + ' | Discard counters are cumulative since boot; amber only while still growing');
			bpCards.push(E('div', { 'class': rowFilterClass(blob).replace(/^tr /, 'gpon-row '), 'data-filter': blob, 'style': 'border-left-color:' + KIND_ACC.info + ';' }, [
				E('div', { 'class': 'gpon-row-h' }, [
					E('span', { 'class': 'gpon-row-name' }, ['BP ' + bp.idx + ' \u00b7 ' + tp]),
					E('span', { 'class': 'gpon-row-tools' }, [infoIcon(info)])
				]),
				E('div', { 'class': 'gpon-stats' }, [
					statBox(_('In good'), numSpan(bp.ibp_good != null ? bp.ibp_good : '-', 'ds')),
					statBox(_('In discard'), numSpan(bp.ibp_discard != null ? bp.ibp_discard : '-', discKind(bp.ibp_discard, 'ibp_discard'))),
					statBox(_('Out good'), numSpan(bp.ebp_good != null ? bp.ebp_good : '-', 'us')),
					statBox(_('Out discard'), numSpan(bp.ebp_discard != null ? bp.ebp_discard : '-', discKind(bp.ebp_discard, 'ebp_discard'))),
					statBox(_('Learn discard'), numSpan(bp.learning_discard != null ? bp.learning_discard : '-', discKind(bp.learning_discard, 'learning_discard')))
				]),
				info
			]));
		});
		dpBody.push(E('div', { 'class': 'gpon-sens-h' }, [_('MAC bridge ports')]));
		dpBody.push(E('div', { 'class': 'gpon-rows' }, bpCards));
	}

	if (Array.isArray(d.gems) && d.gems.length) {
		var gemCards = [];
		d.gems.forEach(function(ge) {
			var grt = rates.gems[ge.gpix] || {};
			var blob = rowTextBlob(['gem', ge.gpix, ge.gem_id, ge.dir, ge.mc ? 'mc' : '', ge.omci ? 'omci' : '', ge.enc ? 'aes' : '']);
			var dsr = ratePart(grt.rx_bps), usr = ratePart(grt.tx_bps);
			var info = infoLines('GPIX ' + ge.gpix + ' | Direction ' + (ge.dir || '?') + ' | Frames DS ' + ge.rx_frames + ' / US ' + ge.tx_frames);
			var flagChips = [tonal(ge.dir || '?', 'info')];
			if (ge.mc) flagChips.push(tonal('MC', 'alt'));
			if (ge.omci) flagChips.push(tonal('OMCI', 'alt'));
			if (ge.enc) flagChips.push(tonal('AES', 'safe'));
			gemCards.push(E('div', { 'class': rowFilterClass(blob).replace(/^tr /, 'gpon-row '), 'data-filter': blob, 'style': 'border-left-color:' + KIND_ACC.us + ';' }, [
				E('div', { 'class': 'gpon-row-h' }, [
					E('span', { 'class': 'gpon-row-name' }, ['GEM ' + (ge.gem_id != null ? ge.gem_id : '-')]),
					E('span', { 'class': 'gpon-row-tools' }, flagChips.concat([infoIcon(info)]))
				]),
				E('div', { 'class': 'gpon-stats' }, [
					statBox('\u25bc ' + _('Speed'), numSpan(grt.rx_bps != null ? dsr[0] + ' ' + dsr[1] : '-', 'ds')),
					statBox('\u25bc ' + _('Data in'), numSpan(fmtBytes(ge.rx_bytes), 'ds')),
					statBox('\u25b2 ' + _('Speed'), numSpan(grt.tx_bps != null ? usr[0] + ' ' + usr[1] : '-', 'us')),
					statBox('\u25b2 ' + _('Data out'), numSpan(fmtBytes(ge.tx_bytes), 'us'))
				]),
				info
			]));
		});
		dpBody.push(E('div', { 'class': 'gpon-sens-h' }, [_('Per-GEM hardware counters')]));
		dpBody.push(E('div', { 'class': 'gpon-rows' }, gemCards));
	}

	secGridChildren.push(makeDetailsSection('sec5', 'sec-dataplane', _('5. Active GPE Dataplane: T-CONTs, Bridge Ports & Per-GEM Counters'),
		_('Shows every forwarding entity inside GPE: T-CONT DBA pipes, Bridge Ports (UNI/ANI forwarding & discard counters), and per-GEM encryption/traffic counters.'),
		dpBody, true));

	if (bhw && bhw.tia_gain_ref != null)
		staticStore.push(specRow(_('BOSA dual-loop servo (TIA / MPD / P0 / P1)'),
			'TIA gain ref/global ' + bhw.tia_gain_ref + '/' + bhw.tia_gain_global + ' | MPD select ref/global ' + bhw.mpd_cal_ref + '/' + bhw.mpd_cal_global + ' | P0 Dref/Dcal ' + nfix(bhw.p0_dref, 1) + '/' + nfix(bhw.p0_dcal, 1) + ' | P1 Dref/Dcal ' + nfix(bhw.p1_dref, 1) + '/' + nfix(bhw.p1_dcal, 1),
			'info', 'LOCKED', 'TIA sel 0..7, P0/P1 Dcal calibrated', 'MPD photodiode dual-loop servo offsets and gain ratios from /proc/driver/optic/monitor.'));
	if (a0 && a0.vendor_name)
		staticStore.push(specRow(_('SFP A0h EEPROM Identity'),
			a0.vendor_name + ' / ' + (a0.vendor_partno || '-') + ' rev ' + (a0.vendor_rev || '-') + ' | SN ' + (a0.serial_no || '-') + ' | OUI ' + (a0.vendor_oui || '-') + ' | DC ' + (a0.datecode || '-'),
			'safe', a0.vendor_name, 'ALCL / G-010S-P', 'SFF-8472 page 0x50 identity advertised to the SFP host cage.'));
	if (staticStore.length)
		secGridChildren.push(makeDetailsSection('sec6', 'sec-static', _('6. Device, Firmware & Configuration (static)'),
			_('Identity, versions and configuration that do not change while running: host interface, OLT/ONU identity, OMCI profile and policy, firmware and calibration, VLANs and T-CONTs, microcode and GPE settings.'),
			[E('div', { 'class': 'gpon-static' }, staticStore)], true));
	nodes.push(E('div', { 'class': 'gpon-sec-grid' }, secGridChildren));
	rootWrap = E('div', { 'class': 'gpon-ov-wrap' + (readOpenPref('info_all', false) ? ' gpon-info-all' : '') }, nodes);
	return rootWrap;
}

return baseclass.extend({
	title: _('GPON ONT, Optical & Microcode Telemetry'),
	load: function() {
		return Promise.all([
			L.resolveDefault(callStatus(), {}),
			L.resolveDefault(callSystemInfo(), {}),
			_boardCache ? Promise.resolve(_boardCache) : L.resolveDefault(callSystemBoard(), {})
		]);
	},
	render: function(res) {
		_pollSeq++;
		var d, sysInfo = {}, board = {};
		if (Array.isArray(res)) {
			d = res[0] || {};
			sysInfo = res[1] || {};
			board = res[2] || {};
			if (board && (board.hostname || board.model || board.kernel))
				_boardCache = board;
		} else {
			d = res || {};
		}
		if (!_paused || !_frozenData) {
			_latest = d;
			_sysInfo = sysInfo;
			if (!_base && (d.onu_dev || d.gtc || d.lan))
				_base = d;
			_frozenRates = computeRates(_prev, d);
			_frozenData = d;
			_frozenSysInfo = sysInfo;
			_prev = d;
		}
		var box = E('div', {}, []);
		function draw() {
			var curD = _paused ? _frozenData : _latest;
			var curS = _paused ? (_frozenSysInfo || {}) : _sysInfo;
			var curR = _frozenRates || { valid: false, gems: {} };
			var tree = buildView(curD, curS, _boardCache || board, _prev, _base, curR, {
				onResetBaseline: function() {
					_base = curD;
					draw();
				}
			});
			while (box.firstChild) box.removeChild(box.firstChild);
			box.appendChild(tree);
			syncStockBlocks();
		}
		if (typeof box.appendChild === 'function') {
			draw();
			if (typeof setTimeout === 'function')
				setTimeout(syncStockBlocks, 80);
		} else {
			/* Test stub fallback where DOM nodes expose .kids instead of appendChild */
			box.kids = [buildView(_frozenData, _frozenSysInfo, _boardCache || board, _prev, _base, _frozenRates, {})];
		}
		return box;
	}
});
