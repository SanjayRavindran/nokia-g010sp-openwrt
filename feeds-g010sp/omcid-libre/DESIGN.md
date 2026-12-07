# omcid-libre — fase 1a en C

Daemon de userspace C11, GPL-2.0-only. El ejecutable sólo usa libc en runtime.
El CLI sin `--device` carga el MIB o procesa tramas desde archivos; no abre
`/dev/onu0`. Esta fase no programa el GPE ni cambia el láser.

## Diseño

- Codec baseline: 48 bytes, device ID `0x0a`, TCI, tipo, clase, instancia,
  32 bytes de contenido, longitud y trailer. Descarta tramas cortas,
  extendidas, sin AR o con integridad inválida. La integridad es una interfaz:
  passthrough para el ioctl y CRC AAL5 disponible para pruebas. El driver
  4.5.0 transmite `gpe_omci_msg.length` sin los cuatro bytes del trailer.
- MIB en memoria: 31 clases de G6 §3–4 y 110 instancias de `custom.ini`.
  Los tamaños, tipos y permisos de los atributos están en `src/classes.c`;
  la tabla se derivó de G.988 y de omci-lib-go v2.2.4 (Apache-2.0), sin
  incorporar su código. El parser entiende comillas, escapes, enteros y
  blobs hexadecimales. Reset restaura el baseline. Upload toma una foto
  estable; Get/Get-next, Set, Create y Delete usan máscaras y result codes.
- El puerto local 47/259 de voz se anota tras cada reset como estado interno
  para su aplicación posterior. Nunca aparece en el upload. ME 148 y los
  otros almacenes opacos no imprimen valores, incluidos los secretos SIP.
- El transporte es `struct omci_transport` con `recv` y `send`. Hay
  implementaciones para archivo, memoria e ioctl. La de ioctl incluye
  directamente los headers dual BSD/GPL 4.5.0 de `gpon-onu-drv` y afirma
  tamaños y offsets clave con `_Static_assert`. Un solo hilo lee el FIFO.
- Los handlers de hardware registran únicamente la operación que aplicarían.
  No hay sockets SIP, ubus, init script ni GPE en esta fase.

## Verificación

`make -C omcid-libre test` compila con gcc `-Wall -Wextra -Werror`
`-fsanitize=address,undefined`. Cubre reset, upload, provisión de G6,
credenciales opacas, rechazos, CLI y transporte de archivo/memoria. Ejecuta
un millón de tramas aleatorias o mutadas. Si hay clang, ejecuta además
100 000 entradas de libFuzzer.

OpenWrt requiere seleccionar el paquete. Para compilar sin editar `.config`:

```sh
cd ../openwrt-25.12
make package/feeds/falcongpon/omcid-libre/compile -j20 V=s CONFIG_PACKAGE_omcid-libre=y
```

MIPS32 big-endian/musl, `-Os`: **24 212 bytes** el ELF con `strip -o`;
OpenWrt `rstrip.sh` lo reduce a **20 501 bytes** dentro del paquete APK.
`readelf -d` muestra sólo `libc.so` como dependencia dinámica. El build
forzado con `CONFIG_PACKAGE_omcid-libre=y` no cambia `.config`; para incluirlo
en una imagen futura hay que seleccionarlo en la configuración del firmware.

## Fase 1b y límites

- Aplicar al GPE los cambios de bridge, bridge port, GEM CTP/IW, pmapper,
  T-CONT, colas, VLAN filter y extended VLAN. Resolver punteros y el gpix
  asignado por hardware antes de responder éxito.
- Materializar 47/259 como BP4/LAN4 sólo con `--voice-bp` (`omci_gpe_arm`).
  Por defecto no se crea. En 1a sólo se anota.
- Confirmar en hardware el largo real del evento OMCI Falcon A2x y quién
  agrega el CRC de salida. El camino ioctl compila, pero no se ejecutó.
- Integrar niveles ópticos, alarmas/AVC, software download, persistencia,
  ubus de credenciales enmascaradas y el servicio de arranque. Las acciones
  fuera del alcance actual devuelven no soportado o una respuesta base.
- El MIB tiene capacidad fija de 256 instancias y 32 filas por tabla. Un
  Set con varias escrituras puede quedar parcialmente aplicado si falla
  una reserva de memoria; el rechazo de una trama truncada ocurre antes
  de modificar atributos.

No se abrió código `omcid`/`ocal` ni otro OMCI sin licencia.

## Fase 1b-B: arranque real, identidad, servicio

Archivos: `src/init.c|h` (secuencia, re-ranging, estado), `src/init_ioctl.c`
(ioctl 4.5.0 sobre `/dev/onu0`, todo por `struct fio_exchange`),
`src/identity.c|h` (lector de `/var/run/gpon/identity`), `files/` (init procd,
UCI, plugin rpcd). Se activa con `omcid-libre --run`; sin `--run` sigue siendo
la fase 1a (sin tocar nodos).

- **Secuencia** (la de fábrica con la identidad del archivo): sonda
  `FIO_PLOAM_STATE_GET` (si el driver ya está inicializado, respawn: no se
  repite ploam/gtc/`gpe_init`; sí se reenvía el enable de módulos bajos, porque
  `gpe_init` no pone `onu_is_initialized()` y ni el ioctl ni `/proc/driver/onu`
  lo exponen), `FIO_PLOAM_INIT` (una vez por vida del driver, marcador en
  `/var/run/omcid/ploam_init`), `GTC_SERIAL_NUMBER_SET`, `GTC_INIT`,
  `GTC_CFG_SET` (los 10 bytes del password van acá: el ioctl está en
  `PRE_GPE_INIT_COMMANDS` y es el `gtccs` de fábrica; no valida contenido,
  diez `0x00` inclusive), `GPE_INIT`, `GTC_PASSWORD_SET` (el 4.5.0 no lo
  admite antes del GPE: `is_cmd_allowed` contesta
  `ONU_STATUS_GPE_NOT_INITIALIZED` y `gtc_password_set` ni se ejecuta; la
  función en sí sólo hace `memcpy` de 10 bytes, `size_in` = 10, y devuelve
  OK),
  `GPE_LOW_LEVEL_MODULES_ENABLE` (la misma selección de módulos; si el ioctl
  falla se loguea y el arranque sigue; -3009, módulo ya prendido, es éxito),
  `lct_setup` (el ingreso del UNI LCT, por defecto 3, a la CPU por excepción,
  y el egreso plano de ese mismo LAN hacia el host; también en respawn; no
  depende de `gpe_apply` ni de que el enable haya salido bien; si falla se
  loguea y se sigue). La captura es `lct_capture` (`mgmt` por defecto, o
  `all`): UCI `omcid.main.lct_capture` y `--lct-capture`. Un valor distinto
  no programa nada.
  Si la línea no se habilita (falta `--line-enable`, o `pon_programmed` es 0),
  `LINE_ENABLE_SET` con enable=0: ahí vive `request_irq` de la TMU,
  y sin esa IRQ nadie drena la cola del LCT. En el frío va justo después de
  `lct_setup`. En el respawn va si `line_get` dice que está apagada y no se
  va a pedir enable=1. enable=0 apaga el TX y no pone `line_on`. Si falla se
  loguea y se sigue. No se manda cuando después va enable=1.
  Si `line_get` ve la línea encendida y la identidad se reprogramó, no se
  manda enable: se adopta. Es el caso de SIGKILL, donde `omcid_stop` no
  corrió. Si `line_get` falla, no se manda ningún enable.
  El respawn reprograma serial, password y cfg en el driver ya inicializado:
  sólo el éxito de los tres pone `pon_programmed`. Si falla alguno, una línea
  heredada encendida se apaga y no se manda enable=1. Si la línea fue pedida,
  la identidad quedó programada y `line_get` la ve apagada, manda enable=1
  después del canal OMCI, igual que el frío. El `omcid_stop` del proceso
  anterior (SIGTERM de procd o de un reload) la había apagado con `gpe_init`
  ya hecho. Sin ese enable=1 la FSM queda en O0 hasta un reboot, un `rmmod`
  o un `--force-hw-init`.
  Después, el canal OMCI. Sin serial y
  password en el archivo (ausente o inválido) no se inventa nada: el GTC se
  inicializa sin identidad y el ranging queda pospuesto.
  `serial_set`, `cfg_set` y `password_set` no abortan `omcid_start`. Si
  falla cualquiera, `pon_programmed` queda en 0 (no hay `line_enable(1)`)
  y igual corren `gpe_init`, `gpe_ll_enable`, `lct_setup` y, si la línea
  no se habilita, `line_enable(0)`. El fallo se loguea (`init: falló …`).
  `ploam_init`, `gtc_init`, `gpe_init` y `omci_enable` siguen siendo fatales.
  El egress de `lct_setup` son dos caminos planos, los dos antes de las
  excepciones. Scheduler = EPN y `qid_per_sb` = 1: la primera cola del
  bloque de fábrica `(epn - 0x40 + 0x10) * 8`.
  El del LAN es el que escribe `net_pdu_write` (`qid = uni*8 + 0x80`):
  EPN = 64 + uni (`ONU_GPE_UNI*_EGRESS_PORT_NUMBER`; `octrll_init` ya deja
  ese número en `OCTRLL.CFG`), scheduler = EPN, cola `0x80 + uni*8`.
  UNI 3 → EPN 67, cola `0x98` (152). El de la CPU es el que lee `lct*`:
  EPN 69, scheduler 69, cola `0xa8` (168). Las 32 redirecciones apuntan a
  esa cola. La tabla es una sola (el índice es el bit de excepción, no el
  perfil): el snooping de una clase vale para cualquier perfil que la
  prenda. El único perfil con bits prendidos es el del UNI LCT; los otros
  UNI quedan en máscara 0. El perfil 5, al que `gpe.c` apunta los GEM, no
  lo escribe `lct_setup`, y `gpe_init` lo deja en 0.
  Los schedulers 64..67 quedan debajo de los T-CONT (desde 93), de la
  excepción genérica (125) y de OMCI (126). El bloque de colas LAN
  `0x80..0x9f` queda debajo de la cola CPU `0xa8` y de las reservadas
  251..255. `gpe_init` sólo crea el camino OMCI (EPN 63, scheduler 126,
  cola 254). Con `gpe_apply=1`, `gpe.c` crea el camino plano de cada
  T-CONT con alloc-id (EPN = índice 0..15, scheduler 93+índice, 8 colas
  desde índice×8). `TCONT_SET` rechaza un EPN mayor que 63, así que el
  LCT (64..69) no sale de ahí: `lct_setup` lo crea siempre; no hay un
  segundo create que saltear para esos EPN. El respawn reescribe los
  mismos registros.
  La fábrica cuelga ocho colas (`0xa8..0xaf`) de un segundo scheduler
  `epn+4` en los EPN 0x44/0x45/0x47, y el camino plano del 0x46 lleva ocho;
  la redirección y la netdev nombran sólo la primera.
  La entrada LAN del UNI queda `valid=1` antes del exception cfg (se lee y
  se reescribe sin tocar las máscaras FID que dejó `gpe_init`). Ese ioctl
  relee la entrada: si `valid` ya es 1, lo conserva. Antes de cualquier
  otro ioctl, los cuatro perfiles quedan con máscara 0: primero el del UNI
  (el que puede traer `0xffffffff` de un `all` anterior) y después los
  otros, para que cambiar `lct_uni` suelte al anterior cuando `lct_setup`
  corre. El clear del propio UNI se reintenta una vez. Si sigue fallando,
  ese perfil no cambió: no se escribe la máscara pedida, el log dice
  `captura anterior puede seguir activa` y `status.json` publica
  `lct_capture_state=previous_may_remain`. El arranque sigue. Si ese clear
  llegó y falla un paso posterior, ese perfil queda en 0 (el PPPoE no se
  desvía por un `0xffffffff` que sí se apagó) y la máscara pedida tampoco
  se escribe. El retorno es un fallo opaco: el log dice que no se escribió
  la máscara pedida y no afirma que haya quedado en 0. UNI o captura
  inválidos vuelven antes de cualquier ioctl y caen en ese mismo fallo
  (`lct_capture_state=unknown`). La máscara pedida es el último ioctl, y
  sólo si todo lo anterior salió bien (`lct_capture_state=applied`).

  Cada bit de `ingress_exception_mask` es una clase
  (`ONU_GPE_EXCEPTION_OFFSET_*` en `drv_onu_resource_gpe.h`) y una entrada
  de `ONU_GPE_REDIRECTION_TABLE`. Prendido: esa clase es excepción. El
  driver documenta `snooping_enable` así: 0, el frame sólo se maneja como
  excepción (no sigue el camino de datos); 1, se maneja como excepción y
  además se copia por el camino de datos. La cabecera que recibe la CPU
  lleva un solo `ex_idx` de 5 bits. El driver no dice qué índice elige si
  varios bits matchean a la vez.

  `all` es el banco: máscara `0xffffffff` y snooping 0 en las 32. El bit
  ETH (0) es todo paquete Ethernet, PPPoE incluido, así que nada de ese
  UNI sigue a la PON.

  `mgmt` (default) es la máscara `0x10010000`: ARP (16) con snooping 1 y
  LOCAL_MAC (28) con snooping 0. El resto queda apagado.

  | bit | clase | mgmt | por qué |
  |---|---|---|---|
  | 0 | ETH | no | Todo Ethernet, PPPoE incluido. Con snooping 0 desvía el tráfico de la casa. Es el bit que hace que `0xffffffff` capture todo. |
  | 1 | ETH_BC | no | Todo broadcast Ethernet, el PADI `0x8863` incluido. El ARP request también es broadcast, pero el bit ARP ya lo selecciona sin llevarse el PADI. |
  | 2 | ETH_MC | no | Multicast de cliente. |
  | 3 | TCP | no | El SSH a lct0 entra por LOCAL_MAC. Este bit se llevaría el TCP que el bridge tiene que pasar. |
  | 4 | UDP | no | Igual que TCP. |
  | 5 | IPV4 | no | El unicast a la MAC de lct0 entra por LOCAL_MAC. Este bit se llevaría el IPv4 de tránsito. |
  | 6 | IPV6 | no | Igual. Un unicast IPv6 a esa MAC entra por LOCAL_MAC sin este bit. |
  | 7 | PPPOE_8864 | no | Sesión PPPoE. Tiene que seguir el camino de datos. |
  | 8 | LEN | no | Reservado (type/length). |
  | 9 | MPLS | no | Reservado. |
  | 10 | IPV4_BC | no | Broadcast IPv4 (DHCP). La gestión es `192.168.1.10` estática. |
  | 11 | IPV4_MC | no | Multicast IPv4 de cliente. |
  | 12 | IPV6_MC | no | Multicast IPv6. |
  | 13 | PPPOE_8863_BC | no | PADI. No aporta al LCT. |
  | 14 | APPLETALK | no | No es gestión. |
  | 15 | IPX | no | No es gestión. |
  | 16 | ARP | sí, snooping 1 | Ethertype `0x0806`, request y reply. El request es broadcast: la DA no es la MAC local, así que LOCAL_MAC no lo ve. Snooping 0 desviaría todo el ARP y no se bridgearía cuando O5 arme el bridge. Snooping 1 lo copia a la CPU (Linux contesta por `192.168.1.10`) y el original sigue el camino de datos. Es la única clase con snooping. |
  | 17 | RARP | no | No se usa. |
  | 18 | NETBEUI | no | No se usa. |
  | 19 | BPDU | no | STP. No es el LCT. |
  | 20 | DHCP | no | La gestión es estática. |
  | 21 | SPECTAG | no | Reservado. |
  | 22 | ICMP | no | El ping a lct0 es unicast a su MAC y entra por LOCAL_MAC. Este bit se llevaría el ICMP de tránsito. |
  | 23 | IGMP_MLD | no | Control multicast de cliente. |
  | 24 | CFM | no | OAM Ethernet. No es el LCT. |
  | 25 | MAC_CTRL | no | Pause. |
  | 26 | PPPOE_8863 | no | Discovery PPPoE. |
  | 27 | OMCI | no | Reservado. El OMCI no entra por el UNI LCT. |
  | 28 | LOCAL_MAC | sí, snooping 0 | La DA iguala la MAC de la CPU local (constantes 11 y 12). Cubre el unicast IP (SSH, ping) y el ARP reply a lct0. Snooping 0: sólo excepción. Esos frames son para el stick y no deben seguir a la PON. |
  | 29 | DOS | no | No es gestión. |
  | 30 | DOS_LEARN | no | No es gestión. |
  | 31 | PARSER | no | Avisos del parser, para depurar. |

  Un ARP request sólo matchea el bit 16 (la DA es broadcast). Un IP unicast
  a lct0 sólo matchea el bit 28, porque IPv4/TCP/ICMP están apagados. Un
  ARP reply a lct0 matchea los dos. Si el firmware elige el 28, se desvía
  y no sale a la PON. Si elige el 16, la CPU igual lo recibe (es una copia)
  y el original también sigue el camino de datos. El LCT funciona en los
  dos casos. El PPPoE no matchea ni el 16 ni el 28: no es excepción.

  La comparación de LOCAL_MAC no la programa `gpe_init`. `gpe_sce_pe_init`
  pone la tabla de constantes (ARRAY, 18 entradas) en 0 y después escribe
  FID, VID, DSCP, TPID, latencia y el modo del meter. No toca
  `ONU_GPE_CONST_LOCALMAC_ADRH` (11, `MAC[47:16]`) ni `ADRL` (12,
  `MAC[15:0]`). Después del init la MAC local es `00:00:00:00:00:00`.
  `gpon-lan` (START=64, después de omcid en 62) lee
  `/sys/class/net/lct0/address` —el `netdev` de UCI, por defecto `lct0`—
  y, si no es todo ceros, manda `FIO_GPE_SCE_MAC_SET`. Ese ioctl es
  `gpe_sce_mac_set` → `gpe_sce_constant_mac_set`, que escribe esas dos
  constantes. El comentario del driver las llama "MAC Address of Local
  CPU, used for LCT", y el bit 28 es "Local MAC filtering" contra esa
  dirección. El log es `gpon-lan: GPE local MAC taken from lct0`.
  `net_lan_mac_set` escribe lo mismo, pero devuelve -1 hasta que
  `onu_is_initialized()` queda en 1, y eso lo pone
  `FIO_GPE_LOW_LEVEL_MODULES_ENABLE` (lo manda omcid). netifd configura
  `lct0` antes: la dirección queda en el netdev y la escritura al GPE
  falla. `gpon-lan` la aplica cuando el GPE ya está arriba. Un
  `set_mac_address` posterior de `lct0` sí llega al GPE, porque para
  entonces el flag ya está. Hasta que `gpon-lan` corre, el bit 28 no
  coincide con la MAC real; el ARP request igual entra por el bit 16.
- **Láser**: no existe ninguna operación de TX en el código. Lo único que puede
  pedir omcid es `FIO_ONU_LINE_ENABLE_SET`. Con `--line-enable` (UCI
  `omcid.main.line_enable=1`, apagado por defecto) y la identidad completa se
  pide enable=1: el driver habilita la FSM PLOAM y el TX lo prende esa FSM
  (gtc/optic) al completar el rango, con la configuración de gpon-optic-drv.
  Sin eso se pide enable=0, que no habilita la FSM. Los parámetros de láser
  del GTC son los de fábrica (0/0/0/0) y sólo cambian por opciones explícitas.
- **Identidad en el MIB**: ONT-G (vendor id, versión, serial), ONT2-G (equipment
  id, OMCC), Software image 0/1 (versión, active, committed). Se escribe en el
  baseline (sobrevive a MIB reset); ausente = no se pisa.
- **Re-ranging**: SIGHUP, o cambio de mtime del archivo detectado en el tick de
  1 s. Si cambió serial o password: línea off, reprograma, línea on (sólo si
  estaba on o se pidió). Si falla a mitad, la línea queda apagada. El HUP no
  reescribe la máscara del LCT: `lct_capture` entra por argv al arrancar.
  `reload` del servicio (el trigger de procd sobre la UCI `omcid`) reinicia
  el daemon si no coinciden con el argv en marcha `lct_capture`, `lct_uni`,
  `line_enable` o `gpe_apply`. Esos cuatro entran sólo al arrancar. Si
  coinciden, o si el daemon no está corriendo, sigue el HUP y no lo arranca.
  `gpe_max_writes` y `gpe_window` no entran en esa comparación: un cambio
  sólo de esos dos, con `gpe_apply` igual, sigue en HUP y el proceso en
  marcha no lo toma. `force_hw_init=1` pendiente (todavía no hubo un
  arranque con la opción) también reinicia. Un HUP no lo aplica.
- **Estado**: `/var/run/omcid/status.json` (estado PLOAM, ONU ID, línea, upload
  hecho, identidad ok/absent/invalid, nº ME, re-rangos,
  `lct_capture_state` en `applied` / `previous_may_remain` / `unknown`;
  sin secretos), expuesto por `ubus call omcid status` mediante el plugin
  exec de rpcd (`/usr/libexec/rpcd/omcid`), sin libubus.
- **`--force-hw-init`**: ignora la sonda y el marcador y vuelve a entrar a
  `ploam_init` / `gtc_init` / `gpe_init`. Con el módulo ya cargado,
  `gpe_sce_pe_init` pone en cero la tabla de constantes del PE. Ahí están
  el modo paquete (`ONU_GPE_CONST_PACKET_ENABLE`, índice 0) y `LOCALMAC`
  (índices 11 y 12). `gpe_sce_constants_set` no restaura el índice 0, y el
  `line_enable(1)` de ese camino no llama a `gpe_sce_process_mode_set`
  porque el `once` del driver ya quedó en true. `sgmii_lan_started` también
  queda en true, así que un enable de SGMII posterior no pone el modo
  paquete. La MAC local la reescribe `gpon-lan setup` (`FIO_GPE_SCE_MAC_SET`).
  El modo paquete no vuelve sin recargar `mod_onu`.
  El argv de procd no lleva el flag: un respawn lo repetiría y volvería a
  borrar las constantes sin correr `gpon-lan`. UCI `force_hw_init=1`
  (apagado por defecto) hace que `start_service` cree
  `/var/run/omcid/force-hw-init` y borre una señal vieja
  `/var/run/omcid/force-gpe-done`. El primer proceso consume el stamp y
  entra al camino frío. Justo después de un `gpe_init` exitoso crea esa
  señal. El init la espera (hasta 30 s) y recién ahí corre
  `/etc/init.d/gpon-lan restart`. Si setup corriera antes, el GPE ya
  estaría inicializado, `wait_gpe` no esperaría, escribiría `LOCALMAC` y
  el `gpe_init` de este proceso la dejaría otra vez en cero. Si la señal
  no llega, el init no llama a gpon-lan. Dejar la opción en 1 hace que
  cada `restart` del servicio (no cada respawn de procd) vuelva a entrar
  a `gpe_init`. Apagarla y reiniciar borra el stamp y la marca
  `/var/run/omcid/force-applied`. Un `--force-hw-init` a mano no llama a
  gpon-lan: hay que correr el setup después de que el proceso haya
  terminado `gpe_init`.
- **Servicio**: `/etc/init.d/omcid` START=62 (después de gpon-identity=09,
  kmodloader y la óptica=60), respawn procd.
- **Un hilo**: poll con timeout de 1 s sobre el fd; `ioctl_recv` devuelve 2 sin
  eventos para que el bucle revise señales y reloj.

Tests: `tests/phase1b.c` (hw falso; init, identidad válida/ausente/inválida,
ME 256/257/7 por OMCI, re-ranging, fallas a mitad, respawn, sin fugas de
secretos en log/estado).

## Fase 1b-A: ME -> GPE (ioctl 4.5.0)

Archivos: `src/gpe.c|h`, `tests/phase1b_gpe.c`. Hook en el MIB (`omci_mib_set_hook`,
en `mib.c`/`omci.h`). Motor de **conciliación**: cada Create/Set/Delete/MIB reset de
las clases 45, 47, 84, 130, 171, 262, 266, 268 (y reset) rederiva del MIB el estado
deseado del GPE, lo compara con lo ya escrito (`have`) y emite solo las diferencias:
altas de la capa baja a la alta, bajas en orden inverso. Las cadenas con punteros
incompletos quedan diferidas (el orden de creación es libre). Si un paso falla se
deshacen los anteriores de esa conciliación, el ME no queda en el MIB y la trama
responde PROCESSING_ERROR; el estado de pools de índices se restaura.
Idempotencia: una pieza cuyo "fin" (estructura exacta a escribir) no cambió no
genera ningún ioctl (test: cero escrituras idénticas). El puerto de voz 47/259
(TP type 4, BP4/LAN4) es estado interno y **no se crea por defecto**. Sólo
aparece si el daemon arranca con `--voice-bp`: `omci_gpe_arm` deja
`omci_gpe_voice_enable` en 1 antes de la conciliación. UCI
`omcid.main.voice_bp` o `gpon_voice.settings.voice_bp`, default 0; con uno
de los dos en 1 alcanza. En un respawn sin esa opción, si el driver conservó
el BP 4 o el LAN 4 en `valid=1`, el arranque los escribe en 0 (`have` nace
vacío y `gpe_init` no se repite). Si ya están en 0 no se reescribe. Con la
voz prendida se repone tras cada MIB reset y no se invalidan las heredadas.
Nunca está en el upload. El volcado de fábrica lo tiene `valid=0`: el script
manual de CPU no es esta provisión.

| ME | ioctl 4.5.0 |
|---|---|
| T-CONT (262) | `FIO_GPE_FLAT_EGRESS_PATH_CREATE` (alta) + `FIO_GPE_TCONT_SET` / `_DELETE` |
| GEM port network CTP (268) | `FIO_GPE_GEM_PORT_ADD` + `_GET` (gpix) / `_SET` / `_DELETE`; DS/US GEM table y `ANI_EXCEPTION_CFG_SET` vía `TABLE_ENTRY_GET/SET/DELETE` |
| GEM IW TP (266) + 802.1p mapper (130) | tabla pmapper por `TABLE_ENTRY_SET/DELETE` (GEM -> cola) |
| MAC bridge service profile (45) | tabla bridge `TABLE_ENTRY_SET/DELETE` |
| MAC bridge port config (47) | `BRIDGE_PORT_CFG_SET`, `TABLE_ENTRY_DELETE` (tabla bridge port) |
| VLAN tagging filter (84) | `TAGGING_FILTER_SET`, `VLAN_FID_ADD/DELETE` |
| Extended VLAN tagging op (171) | `EXT_VLAN_SET` (reglas y tratamientos); tabla extended vlan `TABLE_ENTRY_DELETE`; LAN port table `SET` |

No se cubre: multicast GEM IW TP (si la OLT no lo crea), jerarquía de
Traffic Scheduler (ME 278; el camino US es plano, una cola por hoja),
PM/contadores, alarmas.
La palabra de las tablas DS GEM y US GEM lleva `exception_profile` 5, el
mismo valor que `FIO_GPE_ANI_EXCEPTION_CFG_SET`. El filtro de tagging con
forward operation `0x10` (ME 84: la VID de la lista pasa y el untagged se
descarta) pone `untagged_drop_enable` en esa entrada. Ingreso y egreso
comparten el filtro. El CLI 7.5.3 imprime esos drops en la palabra del BP;
en los headers 4.5.0 esos bits no están y no se emulan (coincidirían con
`local_switching_enable` y `meter_egress_enable`). `umc_flood_disable_ipv6`
tampoco tiene campo en 4.5.0 y no se inventa.
Las tablas VLAN/regla/tratamiento no tienen borrado individual en el driver: quedan
entradas huérfanas (inocuas, no referenciadas). El cableado en `--run` es la
sección siguiente (G13).

## G13: cableado del GPE en `omcid --run` (flag `gpe_apply`)

- **Flag**: UCI `omcid.main.gpe_apply` (default 0) -> `--gpe-apply`. Con 0 no se crea
  ni se adjunta el motor: los handlers de `apply.c` solo registran "aplicaría X" (cero
  ioctl GPE). Con 1, `main.c` hace `omci_gpe_new` + `omci_gpe_io_fd(&io, &fd)` sobre el
  fd real de `/dev/onu0` + `omci_gpe_attach`, **después** de `omcid_start` (GPE_INIT ya
  hecho) y antes de atender tramas. Creates/Sets/Deletes/MIB reset de la OLT se concilian
  contra el GPE; MIB reset desarma en orden inverso (sin cambios de G12a).
- **Voz**: `--voice-bp` (UCI `omcid.main.voice_bp`, default 0, o
  `gpon_voice.settings.voice_bp`) llama `omci_gpe_arm` antes de
  `omci_gpe_attach`. Sin el flag no se crea el BP 4. Sin `gpe_apply` el flag
  no tiene motor y sólo se loguea. En respawn (`hw_was_up`) y sin voz se leen
  el BP 4 y el LAN 4; se escribe `valid=0` sólo si estaba en 1. Un fallo de
  ese barrido se loguea y el daemon sigue. El slot de bridge que apunte al
  BP 4 espera a la conciliación. El paquete `gpon-voice` no trae la opción.
- **Límite de tasa** (`gpe.c`, `io()`): se cuentan los ioctl de **escritura** (TCONT_SET/
  DELETE, FLAT_EGRESS_PATH_CREATE, GEM_PORT_ADD/SET/DELETE, TABLE_ENTRY_SET/DELETE,
  BRIDGE_PORT_CFG_SET, TAGGING_FILTER_SET, EXT_VLAN_SET, VLAN_FID_ADD/DELETE,
  ANI_EXCEPTION_CFG_SET) en una
  ventana fija. Defaults conservadores: **256 escrituras / 60 s** (`gpe_max_writes`,
  `gpe_window`; `--gpe-max-writes N`, `--gpe-window S`; 0 = sin límite). La provisión
  completa de G6, sin el BP de voz y con los dos caminos T-CONT, son 40 escrituras,
  reset 24, reprovisión 40 (104 en total: holgura 2,4×). `omci_gpe_voice_enable`
  suma la escritura del BP 4.
  Al exceder: la escritura que pasa del límite NO llega al driver, el estado queda
  **degradado** (pegajoso hasta reiniciar el daemon), se loguea una línea
  `gpe: DEGRADADO...`, esa trama responde PROCESSING_ERROR y toda conciliación posterior
  (incluso MIB reset) se omite y responde éxito (el MIB sigue respondiendo; el GPE queda como
  estaba). El daemon no aborta. Las lecturas no cuentan. Consecuencia: tras degradar, el GPE
  puede quedar parcialmente programado (el rollback también es escritura y está bloqueado);
  se arregla reiniciando (con módulos recargados o `--force-hw-init`).
- **Estado**: `status.json` / `ubus call omcid status` suman `gpe_apply` (bool),
  `gpe_writes`, `gpe_ioctls`, `gpe_blocked`, `gpe_degraded` (bool), `sip_server` (host del registrar SIP que aprovisionó el OLT: ME 137 → ME 157, sin puerto; vacío si no hay un hostname válido). Sin secretos: nunca ME 148 ni los números.
- **SIGTERM no desarma el GPE**: `omci_gpe_free` no escribe. Motivo: desarmar son decenas de
  escrituras justo al parar (ráfaga = riesgo de colgar la SGMII) y cortaría el tráfico del host
  durante un respawn/reinicio de servicio. Limitación: tras un respawn el motor arranca con
  `have` vacío; las altas idénticas se re-escriben sobre un GPE ya programado (idempotentes).
- Tests (`tests/phase1b_gpe.c`, driver falso): `test_wiring` (flag on = volcado objetivo y
  contadores == ioctl del fake; reset y reprovisión; flag off = 0 ioctl y status
  `gpe_apply:false`), `test_rate_limit` (corte exacto en 12 escrituras, sin ioctl tras
  degradar ni adelantando el reloj, ventanas separadas no cortan, límite 0 = sin límite)
  y `test_tcont_egress` (secuencia path→`TCONT_SET`, structs del camino, colas GEM US 7
  y 18, sin choque con LCT/OMCI, respawn reescribe los mismos caminos).

## Camino de egreso de los T-CONT (US)

Sin scheduler ni cola, el GEM upstream no tiene por dónde salir: con OLT no hay
Internet ni voz. `gpe_init` sólo deja el camino OMCI (EPN 63, scheduler 126, cola
254). `TCONT_CREATE` no programa la TMU si ya está encendida (`gpe_scheduler_create`
vuelve OK sin escribir). El ioctl que sí arma puerto, scheduler, colas y enqueue
es `FIO_GPE_FLAT_EGRESS_PATH_CREATE`, el mismo que usa `lct_setup` para el LCT.

Cuando el ME 262 tiene alloc-id de la OLT (distinto de `0x00FF`/`0xFFFF`):

| campo | valor | por qué |
|---|---|---|
| `num_ports` | 1 | un T-CONT |
| `base_epn` | índice del T-CONT (`me & 0x7fff`) | EPN ANI; `TCONT_SET` no admite > 63 |
| `base_sbid` | `93 + índice` (`ONU_GPE_SCHEDULER_INDEX_TCONT`) | bloque 93..108, bajo 125/126 y sobre LCT 64..69 |
| `base_qid` | `índice × 8` | QID = `me_id & 0x00ff` del ME 277 de fábrica |
| `qid_per_sb` | 8 | una cola por hoja, HOL |

Luego `TCONT_SET` con `reg_egress_port = índice`, `pre_egress_port = 127` (mapea
alloc-id y vuelve a habilitar enqueue). El GEM US (ME 268, dirección 1 o 3) apunta
esa cola: `egress_queue_index = puntero TM & 0x7fff`. En la provisión de G6 eso es
cola 7 (GEM 276, T-CONT 0 hoja 7) y cola 18 (GEM 277, T-CONT 2 hoja 2), las mismas
del volcado `gpe_usgem` de producción.

Tope: índice 0..15 (16 T-CONT × 8 colas = 128, justo bajo `0x80` del LCT). El
baseline trae 8 T-CONT (`0x8000..0x8007`); Antel usa 0 y 2. No hay ioctl de
borrado del camino: el MIB reset hace `TCONT_DELETE` (enqueue off) y deja el
camino en la TMU, igual que las VLAN huérfanas. Un respawn (`have` vacío) lo
reescribe; el ioctl no falla si ya está. `TCONT_CREATE` no se emite.

## Estado O2 (30-10)

La secuencia `gpe_init` → `GPE_LOW_LEVEL_MODULES_ENABLE` → `lct_setup` → `line_enable(0)` permitió ping y SSH por SGMII en el stick 2 sin habilitar GPON. `lct_capture=mgmt` es el default para preservar PPPoE; su forwarding efectivo aún requiere prueba con OLT. Si el clear del perfil del UNI LCT falla también en el reintento, `lct_capture_state` queda en `previous_may_remain` y el daemon sigue: mirar ese campo antes de O5. No está probado en el stick.
