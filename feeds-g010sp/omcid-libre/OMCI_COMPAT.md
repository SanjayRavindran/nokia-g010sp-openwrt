# Compatibilidad OMCI con la OLT (Antel / Huawei)

Comparación de host, 2026-10-30. No se tocó el stick. La referencia de fábrica
es el archivo que el omcid 7.5.3 del stick 2 elige por defecto.

## De dónde sale cada lado

Fábrica. `omcid.sh` de la imagen 7.5.3 (squashfs de image0, mtd2 del dump
2026-10-29) hace `logger "Use OMCI mib file: $mib_file"`. Si no hay
`mib_file` en el env ni un UCI que no sea `custom.ini`, y
`gpon.onu.mib_customized` no es 1, carga
`/etc/mibs/data_1g_8q_us1280_ds512.ini`. Ese archivo no está en el rootfs
viejo de `firmware-mod/`; sí está en el squashfs de image0 (offset
1212297 de `dumps-2026-10-29-stick2/mtd2.bin`). El mismo script, cuando
arma un MIB custom, igual deja fija la cola de ONU2-G:
`0xa0 0xcc 1 1 64 64 1 64 0 0x007f 0 24 48`.

Nuestro baseline es `testdata/custom.ini`, subido por `capture_upload()`
con los tamaños de `src/classes.c`. `gpon-identity` pisa, y sólo esto:
vendor, versión y serial de ONU-G (256); equipment id y OMCC de ONU2-G
(257); versión, is committed, is active e is valid de las dos software
image (7). No pisa product code, cantidad de GEM ni QoS flexibility.
`is_valid` sale de `sw_valid0` / `sw_valid1` (`image0_is_valid` /
`image1_is_valid` del env). Si la variable no está, el archivo lleva 0.
No se deduce de `sw_active`.

La provisión que la OLT de Antel aplica después del upload está en
`~/Software/ma5671a/re-sip/mib_2026-09-28.txt` (sin serial ni claves en
este documento). Crea bridge 45/1, GEM 268 (276, 277, 4095), IW 266, mapper
130, filtro VLAN 84, bridge port 47 y extended VLAN 171, y hace Set del
PPTP 11/0x0101. Usa las colas que ya existen: DS `0x0087`, US `0x8007` y
`0x8012`, y los T-CONT `0x8000` y `0x8002`. Esas clases se pueden crear
acá. El test `replay_antel` no está en esta rama; no se reejecutó.

## Qué coincide

Presentes en los dos MIB, con la misma instancia salvo que se diga otra
cosa: ONU data 2/0, software image 7/0 y 7/1, remote debug 158/0, OLT-G
131/0, ANI-G 263/0x8001 (mismos valores), UNI-G 264/0x0101, PPTP Ethernet
11/0x0101, T-CONT 262/0x8000–0x8007 (alloc-id 0x00ff), 8 colas DS
277/0x0080–0x0087, 64 colas US 277/0x8000–0x803f, schedulers US
278/0xff00–0xff07 apuntando a esos T-CONT, power shedding 133/0, port
mapping 297/0, equipment extension 160/0, IP host 134/0, LOID 65530/0
(operador `CTC`, LOID y clave en cero). ONU-G trae traffic management
option 2 en los dos. OMCC del ini es `0xA0` en los dos; la identidad puede
pisarlo.

El upload parte cada ME por máscara. Un atributo con `F_NOUP` no viaja.
Eso coincide con la letra E/U del volcado de fábrica. La OLT no necesita
que el orden de bytes sea el de un Get sin máscara.

## Diferencias

Gravedad para una OLT Huawei que ya provisionó este modelo. Identidad
cubre vendor, equipment id y OMCC: no se listan como defecto.

| ME | Fábrica (`us1280_ds512`) | omcid-libre | Gravedad |
|---|---|---|---|
| 257 ONU2-G product code | `0x00CC` | `0x00CC` (este slice; antes 0) | era alta: la OLT identifica el producto |
| 257 total GEM port-ID | 64 | 64 (antes 128) | era alta: 128 no es lo que el perfil conoce, y `gpe.c` sólo sigue 40 |
| 257 QoS configuration flexibility | 24 (`0x0018`) | 24 (antes 0) | era alta. Ver abajo |
| 6 UNI, número de puertos | 1 | 1 (antes 4) | era alta: un solo PPTP `0x0101` |
| 5 y 6 UNI, instancia | `0xff01` | `0x0101` | media. El PPTP y el UNI-G siguen en `0x0101`, que es lo que Antel escribe |
| 5 y 6 ANI, tipo | 249 | 248 | media. ANI-G `0x8001` sí coincide |
| 6 ANI, buffers / colas / schedulers | 0, 0, 0 | 8, 72, 9 | baja. ONU2-G ya anuncia 64 y 64 |
| 6, vendor del pack | `HWTC` | `LQDE` | baja. La identidad no lo pisa; ONU-G sí lleva el vendor real |
| 11 PPTP, max frame | 2000 | 1534 | baja. Antel hace Set a 1632 (`0x0660`) |
| 278 DS `0xff42` | existe; padre `0xff43`; las 8 colas DS apuntan a `0xff42` | no existe; las colas apuntan a `0xff43` | media. No se cambió: el `sbid` del GPE sale de ese puntero |
| 277 peso y umbrales | peso 1; DS cuatro veces `0x1556`; US cuatro veces `0x3556`; back-pressure 1 | peso 0; umbrales viejos del comentario (`0x02aa…` DS, `0x0555…` US) | media para el QoS, no para el alta. El GPE no los lee hoy |
| 262 policy | 2 (WRR) | 1 (strict priority) | baja con la provisión de Antel: una cola por T-CONT |
| 278 US, policy | 2 | 0 | baja. El camino plano no usa este byte |
| 278 DS `0xff43`, policy | 1 | 0 | baja |
| 65529 ONU capability | `CTC`, ceros | no está la clase | baja en Antel: el alta es serial + password PLOAM, no LOID |
| 347 IPv6 host | comentada en el ini ("ipv6 multicast error msgs") | instancia 1 vacía, se sube | media. Puede hacer que la OLT intente multicast IPv6 |
| 7 software image, is valid | el daemon de fábrica lo llena desde `imageN_is_valid` | `sw_valid0` / `sw_valid1`; si el env no trae la variable, 0 | era alta. Este slice lo publica. Sigue sin prueba contra la OLT |

QoS configuration flexibility, G.988 9.1.2, bitmap (bit 1 = LSB):

| bit | valor | si está en 1 |
|---|---|---|
| 4 | 8 | la policy del traffic scheduler es RW |
| 5 | 16 | la policy del T-CONT es RW |

24 = 8+16. Las dos policies ya son `OMCI_F_W` en `classes.c`. Anunciar 0 le
dice a la OLT que están cableadas y que no las escriba. Con 0, se queda
con el default del upload (policy 1 en el T-CONT, 0 en el scheduler), que
no es el de fábrica.

El bitmap completo también habla de mover el puerto de la cola, el puntero
al scheduler y el T-CONT del scheduler (bits 1, 2, 3 y 6). Esos bits están
en 0 en la fábrica y acá. No los prendimos.

Un Set de la policy (atributo 3, índice 2) del T-CONT 262 o del traffic
scheduler 278 se guarda y un Get posterior lo devuelve. `gpe.c` no lo
aplica: el sync de 262 sólo copia el alloc-id, y 278 no está entre las
clases que rearman el GPE. El camino plano crea el scheduler sin ese byte.
Cuando llega el Set, omcid loguea `policy del T-CONT guardada; el GPE no la
aplica` o la frase equivalente del scheduler. En O5 hay que mirar si la
OLT manda ese Set. El 24 se mantiene: es el valor con el que Antel ya
trabaja. Un Set del peso (atributo 4 del scheduler) no usa ese aviso.

## Mensajes

Códigos de G.988 (no son consecutivos: 5, 7 y 10 no existen). Respuesta
con AK, sin AR, device `0x0A`, 48 bytes. `result_only` pone el código en el
primer byte del contenido y el resto en cero. No hay crash: el dispatch
tiene default.

| tipo | mensaje | estado |
|---|---|---|
| 4 | Create | soportado. Clase sin create → not supported (2). Duplicado → instance exists (7) |
| 6 | Delete | soportado. Baseline → processing (1), no se borra |
| 8 | Set | soportado, máscara y attribute failure (9) |
| 9 | Get | soportado. Tabla → largo de 4 bytes; el cuerpo va por get-next |
| 11 | Get all alarms | si la clase y la instancia existen, contenido en cero: 0 alarmas siguientes. Clase desconocida → 4. Instancia ausente → 5. No se emiten alarmas |
| 12 | Get all alarms next | parameter error (3), siempre. Con 0 alarmas la OLT no debería pedirlo |
| 13 | MIB upload | soportado sobre ONU data 2/0. Otra clase conocida → processing. Clase desconocida → 4 |
| 14 | MIB upload next | soportado. Secuencia fuera de rango → contenido en cero |
| 15 | MIB reset | soportado sobre 2/0. Restaura el baseline |
| 16 | Alarm | lo origina el ONU. No se genera. Si llega una petición, not supported (2) |
| 17 | AVC | igual que alarm: no se genera |
| 18 | Test | not supported (2), bien formado. La OLT lo manda a ANI-G para la potencia |
| 19 | Start software download | not supported en esta rama |
| 20 | Download section | not supported en esta rama |
| 21 | End software download | not supported en esta rama |
| 22 | Activate software | not supported |
| 23 | Commit software | not supported |
| 24 | Synchronize time | soportado en ONU-G/0. Guarda 7 bytes y responde 0. No mueve el reloj del sistema. Otra clase → 2 |
| 25 | Reboot | not supported (2), bien formado |
| 26 | Get next | soportado. Un solo bit en la máscara. Tabla vacía o secuencia de más → parameter error |
| 27 | Test result | lo origina el ONU. Si llega, not supported |
| 28 | Get current data | not supported. Es el poll de PM |
| 29 | Set table | not supported. Antel manda cada fila de extended VLAN con Set |
| otro | — | not supported (2) |

`tests/phase1a.c` ya exige código 2 para 25, 18, 27, 19, 20, 21, 22, 23,
28, 29 y 31, con AK.

Software download. En el árbol principal hay WIP sin commitear (`swdl.c`,
y toques a `mib.c`, `omci.h`, `Makefile`). No se trajo a esta rama. Ese
WIP, si hay directorio, acepta start / section / end, guarda la imagen y
verifica el CRC del end. Activate y commit se rechazan siempre: la ME 7 no
cambia y la imagen no se aplica. Sin directorio sigue en not supported.

## Prioridad para O5

Hecho en este slice, con test de upload:

1. ONU2-G anuncia product code `0x00CC`, 64 GEM y QoS flexibility 24.
2. El circuit pack UNI anuncia 1 puerto.
3. `is_valid` de cada software image es `imageN_is_valid` del env
   (`sw_valid0` / `sw_valid1`). Si falta, 0. Queda en el baseline y
   sobrevive al MIB reset.

Antes de dar la línea por buena en la OLT:

1. ME 347. Fábrica la sacó por mensajes de error de multicast IPv6. Decidir
   si se baja del baseline antes de la ventana.
2. Si la OLT hace Set de la policy de 262 o 278, el MIB cambia y el GPE
   no. Confirmar en la captura de O5 si ese Set aparece.
3. Tipo ANI 248 contra 249, e instancia `0x0101` contra `0xff01` del
   cardholder y el circuit pack UNI. Antel escribe el PPTP `0x0101`; no
   está visto que exija `0xff01`. Confirmarlo en el primer upload real.
4. Test (18) de ANI-G. No bloquea el registro; la OLT se queda sin potencia
   óptica. Respuesta actual: not supported, bien formada.
5. Alarmas y AVC. Sin ellos la OLT no ve LOS, SF/SD ni dying gasp por OMCI.
   Get all alarms hoy dice cero y es verdad: no hay tabla.
6. No rearmar el scheduler `0xff42` ni los umbrales `0x1556`/`0x3556` sin
   mirar el `sbid` en `gpe.c`. Las colas que Antel cita ya existen.
7. `NGEM` en `gpe.c` es 40 y el upload dice 64, como la fábrica. El perfil
   de Antel crea 3 GEM. Un create número 41 responde error. Preexistente;
   no se tocó `gpe.c`.

Después del alta, no bloquea O5:

- Get current data y las ME de PM (24, 312, y las que la OLT cree). Hoy
  una clase ausente en Get da unknown ME; un Get current data da not
  supported.
- Reboot (25).
- Activate / commit de software, y aplicar la imagen. El volcado del WIP
  no está en esta rama.
- ME 65529.
- Vendor `LQDE` en los circuit pack.
- Synchronize time no ajusta el reloj de la caja.
- Get all alarms dirigido a la clase 0 (el estándar dice que la clase no
  se usa). Hoy eso es unknown ME. Huawei suele mandarlo a ONU-G/0, y ese
  camino responde 0 alarmas.

## Qué no se verificó en hardware

No hubo ssh, serie, netns ni flash. No se corrió el build de OpenWrt. El
upload se vio en `make -C omcid-libre test`, no contra la OLT. No se
capturó el MIB upload byte a byte del omcid 7.5.3 en línea: la comparación
es el ini que ese proceso carga, más el volcado ya provisionado de Antel.
No se sabe si la OLT de Antel exige `is_valid=1` para terminar el alta.
El valor que se anuncia es el del env (`image0_is_valid` /
`image1_is_valid` del stick 2 están en 1 en el dump de octubre); no se
leyó el env del stick en esta pasada.
