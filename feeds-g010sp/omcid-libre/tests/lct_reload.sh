#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# reload de omcid: un cambio de lct_capture reinicia el daemon. HUP no
# reescribe la máscara de excepción. No toca procd ni /proc del host.
set -eu
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
# El host puede tener /etc/config/gpon_voice. No debe colarse en el test.
OMCID_GPON_VOICE_CONFIG=$t/no-gpon-voice
fails=0

fail() {
	echo "FAIL: $*" >&2
	fails=$((fails + 1))
}

config_load() { :; }
config_get() {
	# config_get VAR section option default
	eval "$1=\${STUB_$3-\$4}"
}
logger() { printf '%s\n' "$*" >> "$t/log"; }
procd_send_signal() {
	hups=$((hups + 1))
	printf '%s\n' "$*" >> "$t/hup"
}
restart() { restarts=$((restarts + 1)); }

# shellcheck disable=SC1091
. "$here/../files/omcid.init"

hups=0
restarts=0
: > "$t/log"
: > "$t/hup"

check_action() {
	got=$(omcid_lct_reload_action "$1" "$2")
	if [ "$got" != "$3" ]; then
		fail "action want=$1 running=$2: got '$got', want '$3'"
	fi
}

# Proceso en marcha con otra captura: restart. Igual, o sin proceso: HUP.
check_action mgmt all restart
check_action all mgmt restart
check_action mgmt mgmt hup
check_action all all hup
check_action mgmt down hup
check_action all down hup
# Sin el flag el daemon usa mgmt. all en UCI tiene que reiniciar.
check_action all unset restart
check_action mgmt unset hup
# UCI inválida se normaliza a mgmt.
check_action raro all restart
check_action raro mgmt hup
check_action raro down hup

printf '%s\0%s\0%s\0%s\0' /usr/sbin/omcid-libre --run --lct-capture all \
	/etc/omcid-libre/custom.ini > "$t/cmd-all"
printf '%s\0%s\0%s\0%s\0' /usr/sbin/omcid-libre --run --lct-capture mgmt \
	/etc/omcid-libre/custom.ini > "$t/cmd-mgmt"
printf '%s\0%s\0' /usr/sbin/omcid-libre --run > "$t/cmd-unset"

OMCID_CMDLINE_FILE=$t/cmd-all
got=$(omcid_running_lct_capture)
[ "$got" = all ] || fail "cmdline all: '$got'"
OMCID_CMDLINE_FILE=$t/cmd-mgmt
got=$(omcid_running_lct_capture)
[ "$got" = mgmt ] || fail "cmdline mgmt: '$got'"
OMCID_CMDLINE_FILE=$t/cmd-unset
got=$(omcid_running_lct_capture)
[ "$got" = unset ] || fail "cmdline sin flag: '$got'"
OMCID_CMDLINE_FILE=$t/no-such
got=$(omcid_running_lct_capture)
[ "$got" = down ] || fail "sin proceso: '$got'"

# El trigger de procd llama reload_service. all en marcha y UCI mgmt reinicia.
STUB_lct_capture=mgmt
OMCID_CMDLINE_FILE=$t/cmd-all
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$restarts" = 1 ] || fail "reload all→mgmt no reinició ($restarts)"
[ "$hups" = 0 ] || fail "reload all→mgmt mandó HUP"
grep -q 'lct_capture=mgmt' "$t/log" || fail "reload all→mgmt no logueó"

# Misma captura: sigue el HUP de la identidad.
STUB_lct_capture=all
OMCID_CMDLINE_FILE=$t/cmd-all
hups=0
restarts=0
reload_service
[ "$hups" = 1 ] || fail "reload sin cambio de captura no mandó HUP"
[ "$restarts" = 0 ] || fail "reload sin cambio de captura reinició"
grep -q 'HUP' "$t/hup" || fail "la señal no es HUP"

# Servicio parado: no lo arranca el reload.
STUB_lct_capture=mgmt
OMCID_CMDLINE_FILE=$t/no-such
hups=0
restarts=0
reload_service
[ "$hups" = 1 ] || fail "reload con el daemon parado no mandó HUP"
[ "$restarts" = 0 ] || fail "reload con el daemon parado lo arrancó"

# UNI, línea y gpe_apply. El HUP no los reescribe.
# 9 argumentos: voz 0/0 y el 9.º es el resultado.
# 11: want_voice run_voice resultado.
check_boot() {
	local wv=0 rv=0 exp

	if [ "$#" -ge 11 ]; then
		wv=$9
		rv=${10}
		exp=${11}
	else
		exp=$9
	fi
	got=$(omcid_reload_action "$1" "$2" "$3" "$4" "$5" "$6" "$7" "$8" "$wv" "$rv")
	if [ "$got" != "$exp" ]; then
		fail "boot $* : got '$got'"
	fi
}

# cap want/run, uni want/run, line want/run, gpe want/run, resultado
check_boot mgmt mgmt 3 unset 0 0 0 0 hup
check_boot mgmt mgmt 0 0 0 0 0 0 hup
check_boot mgmt mgmt 0 3 0 0 0 0 restart
check_boot mgmt mgmt 3 0 0 0 0 0 restart
check_boot mgmt mgmt 9 unset 0 0 0 0 hup
check_boot mgmt mgmt 3 bad 0 0 0 0 restart
check_boot mgmt mgmt 3 3 1 0 0 0 restart
check_boot mgmt mgmt 3 3 1 1 0 0 hup
check_boot mgmt mgmt 3 3 yes 1 0 0 hup
check_boot mgmt mgmt 3 3 0 0 1 0 restart
check_boot mgmt mgmt 3 3 0 0 1 1 hup
check_boot all mgmt 3 3 0 0 0 0 restart
check_boot mgmt down 0 0 1 1 1 1 hup
# voice_bp. Los callers de 8+resultado siguen con voz 0/0.
check_boot mgmt mgmt 3 3 0 0 0 0 1 0 restart
check_boot mgmt mgmt 3 3 0 0 0 0 0 1 restart
check_boot mgmt mgmt 3 3 0 0 0 0 1 1 hup
check_boot mgmt mgmt 3 3 0 0 0 0 yes 1 hup
check_boot mgmt down 0 0 1 1 1 1 1 0 hup

printf '%s\0%s\0%s\0%s\0%s\0' /usr/sbin/omcid-libre --run --lct-capture mgmt \
	--lct-uni 0 > "$t/cmd-uni0"
printf '%s\0%s\0%s\0%s\0%s\0' /usr/sbin/omcid-libre --run --line-enable \
	--lct-capture mgmt > "$t/cmd-line"
printf '%s\0%s\0%s\0%s\0%s\0%s\0%s\0' /usr/sbin/omcid-libre --run --lct-capture mgmt \
	--gpe-apply --gpe-max-writes 256 > "$t/cmd-gpe"
printf '%s\0%s\0%s\0%s\0%s\0%s\0' /usr/sbin/omcid-libre --run --lct-uni 3 \
	--lct-capture mgmt --line-enable --gpe-apply > "$t/cmd-all-on"

# Misma captura, otro UNI: reinicia.
STUB_lct_capture=mgmt
STUB_lct_uni=3
STUB_line_enable=0
STUB_gpe_apply=0
OMCID_CMDLINE_FILE=$t/cmd-uni0
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$restarts" = 1 ] || fail "reload uni 0→3 no reinició ($restarts)"
[ "$hups" = 0 ] || fail "reload uni 0→3 mandó HUP"
grep -q 'lct_uni=3' "$t/log" || fail "reload de uni no logueó"

# Misma captura y mismo UNI explícito: HUP.
STUB_lct_uni=0
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$hups" = 1 ] || fail "reload con el mismo uni no mandó HUP"
[ "$restarts" = 0 ] || fail "reload con el mismo uni reinició"

# line_enable 0→1.
STUB_lct_uni=3
STUB_line_enable=1
OMCID_CMDLINE_FILE=$t/cmd-mgmt
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$restarts" = 1 ] || fail "reload line_enable 0→1 no reinició ($restarts)"
[ "$hups" = 0 ] || fail "reload line_enable mandó HUP"
grep -q 'line_enable=1' "$t/log" || fail "reload de línea no logueó"

# El proceso ya tiene --line-enable y la UCI también: HUP.
OMCID_CMDLINE_FILE=$t/cmd-line
hups=0
restarts=0
reload_service
[ "$hups" = 1 ] || fail "reload con la misma línea no mandó HUP"
[ "$restarts" = 0 ] || fail "reload con la misma línea reinició"

# gpe_apply 0→1, aunque el límite de escrituras no se compara solo.
STUB_line_enable=0
STUB_gpe_apply=1
OMCID_CMDLINE_FILE=$t/cmd-mgmt
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$restarts" = 1 ] || fail "reload gpe_apply 0→1 no reinició ($restarts)"
[ "$hups" = 0 ] || fail "reload gpe_apply mandó HUP"
grep -q 'gpe_apply=1' "$t/log" || fail "reload de gpe_apply no logueó"

# gpe ya prendido y la UCI igual: HUP. --gpe-max-writes no dispara restart.
STUB_gpe_apply=1
OMCID_CMDLINE_FILE=$t/cmd-gpe
hups=0
restarts=0
reload_service
[ "$hups" = 1 ] || fail "reload con el mismo gpe_apply no mandó HUP"
[ "$restarts" = 0 ] || fail "reload con el mismo gpe_apply reinició"

# Todo prendido y el argv coincide: HUP.
STUB_lct_uni=3
STUB_line_enable=1
STUB_gpe_apply=1
OMCID_CMDLINE_FILE=$t/cmd-all-on
hups=0
restarts=0
reload_service
[ "$hups" = 1 ] || fail "reload con argv igual no mandó HUP"
[ "$restarts" = 0 ] || fail "reload con argv igual reinició"

# Parado, aunque la UCI pida línea y gpe: no lo arranca.
STUB_line_enable=1
STUB_gpe_apply=1
STUB_lct_uni=0
OMCID_CMDLINE_FILE=$t/no-such
hups=0
restarts=0
reload_service
[ "$hups" = 1 ] || fail "reload parado con línea pedida no mandó HUP"
[ "$restarts" = 0 ] || fail "reload parado con línea pedida lo arrancó"

# force_hw_init pendiente reinicia una vez. Con la marca, un reload no.
OMCID_FORCE_APPLIED=$t/force-applied
OMCID_FORCE_STAMP=$t/force-stamp
OMCID_FORCE_GPE_DONE=$t/force-gpe-done
OMCID_FORCE_GPE_WAIT=0
rm -f "$t/force-applied" "$t/force-stamp" "$t/force-gpe-done"
STUB_force_hw_init=1
STUB_lct_capture=mgmt
STUB_lct_uni=3
STUB_line_enable=0
STUB_gpe_apply=0
OMCID_CMDLINE_FILE=$t/cmd-mgmt
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$restarts" = 1 ] || fail "force pendiente no reinició ($restarts)"
[ "$hups" = 0 ] || fail "force pendiente mandó HUP"
grep -q 'force_hw_init=1 pending' "$t/log" || fail "force pendiente no logueó"

: > "$t/force-applied"
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$hups" = 1 ] || fail "force ya aplicado no mandó HUP"
[ "$restarts" = 0 ] || fail "force ya aplicado volvió a reiniciar"
if grep -q 'pendiente' "$t/log"; then
	fail "force ya aplicado volvió a anunciarse pendiente"
fi

if omcid_force_pending 0; then
	fail "force 0 está pendiente"
fi
rm -f "$t/force-applied"
if omcid_force_pending 1; then
	:
else
	fail "force 1 sin marca no está pendiente"
fi
: > "$t/force-applied"
if omcid_force_pending 1; then
	fail "force 1 con marca sigue pendiente"
fi

: > "$t/force-gpe-done"
omcid_arm_force_stamp 1
[ -f "$t/force-stamp" ] || fail "arm no creó el stamp"
[ -f "$t/force-applied" ] || fail "arm no marcó el force como aplicado"
[ ! -f "$t/force-gpe-done" ] || fail "arm dejó la señal vieja de gpe_init"
omcid_arm_force_stamp 0
[ ! -f "$t/force-stamp" ] || fail "arm 0 dejó el stamp"
[ ! -f "$t/force-applied" ] || fail "arm 0 dejó la marca"

# gpon-lan sólo si este arranque usó force.
OMCID_GPON_LAN_INIT=$t/gpon-lan
cat > "$t/gpon-lan" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$t/lan-log"
EOF
chmod +x "$t/gpon-lan"
: > "$t/lan-log"
: > "$t/log"
rm -f "$t/force-gpe-done"
omcid_kick_lan_if_force 0
[ ! -s "$t/lan-log" ] || fail "force 0 corrió gpon-lan"
if grep -q 'gpon-lan' "$t/log"; then
	fail "force 0 logueó gpon-lan"
fi
omcid_kick_lan_if_force 1
[ ! -s "$t/lan-log" ] || fail "sin señal de gpe_init corrió gpon-lan"
grep -q 'gpe_init did not signal' "$t/log" || fail "sin señal de gpe_init no se loguea"
: > "$t/force-gpe-done"
: > "$t/log"
omcid_kick_lan_if_force 1
grep -q '^restart$' "$t/lan-log" || fail "force 1 no reinició gpon-lan"
grep -q 'LOCALMAC' "$t/log" || fail "force 1 no explicó el reinicio de gpon-lan"
[ ! -f "$t/force-gpe-done" ] || fail "el kick dejó la señal de gpe_init"

cat > "$t/gpon-lan" << EOF
#!/bin/sh
exit 1
EOF
: > "$t/force-gpe-done"
: > "$t/log"
omcid_kick_lan_if_force 1
grep -q 'gpon-lan restart failed' "$t/log" || fail "un gpon-lan que falla no se loguea"

grep -q 'omcid_arm_force_stamp "\$force_hw_init"' "$here/../files/omcid.init" || \
	fail "start_service no arma el stamp"
grep -q 'omcid_kick_lan_if_force "\$force_hw_init"' "$here/../files/omcid.init" || \
	fail "start_service no corre gpon-lan tras force"
grep -q '/var/run/omcid/force-hw-init' "$here/../files/omcid.init" || \
	fail "el init no nombra el stamp"
grep -q '/var/run/omcid/force-hw-init' "$here/../src/main.c" || \
	fail "el daemon no consume el mismo stamp"
grep -q '/var/run/omcid/force-gpe-done' "$here/../files/omcid.init" || \
	fail "el init no espera la señal de gpe_init"
grep -q '/var/run/omcid/force-gpe-done' "$here/../src/main.c" || \
	fail "el daemon no crea la señal de gpe_init"
grep -q 'procd_add_reload_trigger omcid gpon gpon_voice' "$here/../files/omcid.init" || \
	fail "un cambio de config gpon o gpon_voice no dispara el reload de omcid"

# voice_bp: omcid o gpon_voice. Cualquiera en 1 pide el BP 4.
[ "$(omcid_voice_bp_enabled 0 0)" = 0 ] || fail "voice 0,0 no queda apagado"
[ "$(omcid_voice_bp_enabled 1 0)" = 1 ] || fail "voice omcid=1"
[ "$(omcid_voice_bp_enabled 0 1)" = 1 ] || fail "voice gpon=1"
[ "$(omcid_voice_bp_enabled 0 on)" = 1 ] || fail "voice on"
[ "$(omcid_voice_bp_enabled '' '')" = 0 ] || fail "voice vacío no queda apagado"
[ "$(omcid_voice_bp_enabled yes 0)" = 1 ] || fail "voice yes"

unset OMCID_GPON_VOICE_BP
unset STUB_voice_bp
[ "$(omcid_voice_bp_want)" = 0 ] || fail "sin opciones el BP 4 queda prendido"
STUB_voice_bp=1
[ "$(omcid_voice_bp_want)" = 1 ] || fail "omcid.voice_bp=1 no pide el BP"
STUB_voice_bp=0
OMCID_GPON_VOICE_BP=1
[ "$(omcid_voice_bp_want)" = 1 ] || fail "gpon_voice.voice_bp=1 con omcid en 0 no pide el BP"
STUB_voice_bp=1
OMCID_GPON_VOICE_BP=0
[ "$(omcid_voice_bp_want)" = 1 ] || fail "omcid en 1 no alcanza si gpon está en 0"
OMCID_GPON_VOICE_BP=
[ "$(omcid_voice_bp_want)" = 1 ] || fail "gpon vacío apagó omcid"
STUB_voice_bp=0
OMCID_GPON_VOICE_BP=0
[ "$(omcid_voice_bp_want)" = 0 ] || fail "los dos en 0 dejan el BP prendido"

# El config instalado trae 0. gpon_voice no trae la opción.
grep -q "option voice_bp '0'" "$here/../files/omcid.config" || \
	fail "omcid.config no trae voice_bp en 0"
if grep -q voice_bp "$here/../../gpon-voice/files/gpon_voice.config"; then
	fail "gpon_voice.config no debe traer voice_bp"
fi

printf '%s\0%s\0%s\0%s\0%s\0' /usr/sbin/omcid-libre --run --lct-capture mgmt \
	--voice-bp > "$t/cmd-voice"

# 0→1 reinicia. El HUP no crea el BP 4.
# force_hw_init quedó en 1 en el bloque anterior y sin marca: un HUP
# se convertiría en restart. Acá la voz se prueba sola.
STUB_force_hw_init=0
STUB_lct_capture=mgmt
STUB_lct_uni=3
STUB_line_enable=0
STUB_gpe_apply=0
STUB_voice_bp=1
OMCID_GPON_VOICE_BP=0
OMCID_CMDLINE_FILE=$t/cmd-mgmt
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$restarts" = 1 ] || fail "reload voice_bp 0→1 no reinició ($restarts)"
[ "$hups" = 0 ] || fail "reload voice_bp 0→1 mandó HUP"
grep -q 'voice_bp=1' "$t/log" || fail "reload de voice_bp no logueó"

# gpon_voice en 1 y omcid en 0 también reinicia.
STUB_voice_bp=0
OMCID_GPON_VOICE_BP=1
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$restarts" = 1 ] || fail "reload gpon_voice 0→1 no reinició ($restarts)"
[ "$hups" = 0 ] || fail "reload gpon_voice mandó HUP"

# Los dos piden voz y el proceso ya tiene el flag: HUP.
STUB_voice_bp=1
OMCID_GPON_VOICE_BP=0
OMCID_CMDLINE_FILE=$t/cmd-voice
hups=0
restarts=0
reload_service
[ "$hups" = 1 ] || fail "reload con el mismo voice_bp no mandó HUP"
[ "$restarts" = 0 ] || fail "reload con el mismo voice_bp reinició"

# Apagar la voz que el proceso tenía: reinicia.
STUB_voice_bp=0
OMCID_GPON_VOICE_BP=0
hups=0
restarts=0
: > "$t/log"
reload_service
[ "$restarts" = 1 ] || fail "reload voice_bp 1→0 no reinició ($restarts)"
[ "$hups" = 0 ] || fail "reload voice_bp 1→0 mandó HUP"
grep -q 'voice_bp=0' "$t/log" || fail "reload al apagar la voz no logueó"

unset STUB_voice_bp
unset OMCID_GPON_VOICE_BP

n=$(grep -c 'omci_gpe_arm(' "$here/../src/main.c")
[ "$n" -ge 2 ] || fail "main no llama omci_gpe_arm ($n)"
grep -q -- '--voice-bp' "$here/../src/main.c" || fail "main no tiene --voice-bp"
grep -q 'omcid_voice_bp_want' "$here/../files/omcid.init" || \
	fail "el init no lee voice_bp"
grep -q -- '--voice-bp' "$here/../files/omcid.init" || \
	fail "el init no pasa --voice-bp"
awk '
	/--voice-bp/ && !seen { voice = NR; seen = 1 }
	/procd_append_param command "\$INI"/ { ini = NR }
	END { exit !(voice && ini && voice < ini) }
' "$here/../files/omcid.init" || fail "el flag de voz no queda antes del ini"

# Los tests de arriba dejan STUB_*. El final no vuelve a llamar reload.

if [ "$fails" -ne 0 ]; then
	echo "lct_reload: $fails fallas" >&2
	exit 1
fi
echo "lct_reload: ok"
