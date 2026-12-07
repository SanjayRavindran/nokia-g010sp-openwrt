# Replay de la provisión OMCI de Antel

## Regresión de voz y respawn (2026-10-31)

`build/replay_antel --voice-bp` reproduce la provisión con el PPTP físico
en LAN 3 y el puerto interno de voz en LAN 4. Comprueba BP3/BP4, sus índices
de interworking y colas, bridge y FID 111/10. Repite las mismas tramas con
un motor nuevo y el hardware falso conservado, como en un respawn. El driver
GPL devuelve `GPE_STATUS_EXISTS` al agregar un FID que ya existe; esa
respuesta es éxito para la conciliación y no debe impedir que se apliquen
los BP posteriores. El test exige que ocurran las dos respuestas de FID
existente y que los puertos sigan presentes al final.

La captura de la corrida real con `voice_bp=1` en O3 no contiene una traza
OMCI de la corrida que llegó a O5. Este replay confirma el fallo de respawn
y el estado final esperado para las tramas conocidas; no demuestra que la
OLT enviara esas mismas tramas en esa corrida.

Corrida de host del 2026-10-30. El volcado y las capturas de fábrica se leen
de `~/Software/ma5671a/re-sip/` y no se copian al repo. Este informe no
trae MAC ni serial. No se tocó el stick.

## Herramientas

`tools/mib2omci.py` convierte el volcado `### meg <clase> <instancia>` en
tramas OMCI baseline de 48 bytes: MIB reset, create con los atributos
set-by-create y set del resto. Los atributos de tabla van un set por fila.
La metadata de tamaño y acceso copia `src/classes.c`. Un set no incluye
atributos que el codec rechazaría (no escribibles).

`tests/replay_antel.c` genera esas tramas y las sirve llamando a
`omcid_main` con `--frames ENTRADA SALIDA --gpe-apply --gpe-max-writes
256 --gpe-window 60 INI`. Es la misma entrada que el binario. Ese binario
de test envuelve `ioctl` (`-Wl,--wrap=ioctl`) y no abre `/dev/onu0`.
Además ejecuta `build/omcid-libre` sin envolver:

- `--frames` sin flags de GPE sale 0 y todas las respuestas OMCI son
  éxito: el motor no queda enganchado.
- el mismo comando más `--gpe-apply --gpe-max-writes 256 --gpe-window 60`
  sale 0, y alguna respuesta deja de ser éxito porque no hay `--device`
  y el fd queda en -1. Eso prueba que el flag enganchó el GPE.

`--frames` acepta esos flags y un `--device RUTA` opcional. Sin
`--device` no abre `/dev/onu0`. `phase1a` sigue usando `--frames ENTRADA
SALIDA INI` sin GPE. Si el volcado no está, el test imprime una línea y
sale 0, así `make -C omcid-libre test` no falla en una máquina sin
`re-sip/`. Si falta `estado_gpe` o `estado_forwarding`, el motor se
sigue comparando contra el modelo fijo (la columna se llama `modelo`) y
la última línea es `replay_antel: skipped (sin captura de fábrica, N
fallas de motor)`. Sale 0 sólo si el motor coincidió. No imprime `ok`.
El propio test se reejecuta con dos rutas inexistentes y exige eso. Con
las dos capturas, corre el baseline y un segundo pase con `--alloc` de
ejemplo.

La ME 134 se emite: dos Set de los atributos que el codec deja escribir.
137, 148, 157, 347 y 65530 siguen fuera (este volcado no las trae). El
T-CONT (262) no viene en el volcado: sin `--alloc ME=VALOR` no se inventa
un alloc-id y el baseline sigue en `0x00ff`, que el motor no programa.
Las colas que citan los GEM (US `0x8007` y `0x8012`, DS `0x0087`) ya
están en `custom.ini`. No se crea la ME 277.

Orden elegido, referente antes que el puntero, para que el primer hueco
del pool coincida con el índice de fábrica:

1. MIB reset (clase 2, instancia 0).
2. T-CONT, solo si se pasó `--alloc`.
3. Bridge 45/1.
4. GEM CTP 268 en el orden del volcado: 276, 277, 4095 (gpix 0, 1, 2).
5. IW TP 266 (276, luego 277).
6. Mapper 130 (257 voz, luego 258 internet).
7. Filtro VLAN 84 (257, 258, 8321).
8. Bridge port 47 (257, 258, 511, 8321).
9. Extended VLAN 171 (create, set de TPID, un set por fila).
10. Set del PPTP 11/257, ceros incluidos.
11. Dos Set de IP host 134/0. Atributos escribibles 0, 2, 3, 4, 5, 6 y 7,
    todos en cero en este volcado. La MAC (atributo 1) no entra: en
    `classes.c` es solo lectura. El atributo 15 no está en el volcado y
    no se inventa.

Poner el UNI antes que los mapper le habría robado el BP 0. Por eso este
orden no sigue el paréntesis del encargo (bridge, puertos, mapper, GEM).

El parser del volcado trata como encabezado de atributo una línea cuyo
primer token es el índice y que trae tamaño `Nb` y tipo. En el volcado
los índices ≥ 10 empiezan en la columna 0. La prueba de que no se mezclan
con el atributo anterior es el set del PPTP: max frame 1632 (`0x0660`) y
modo 2 (bridged).

## Resultado

`make -C omcid-libre test` (ASan y UBSan, y el fuzz si hay clang) sale 0.
`./build/replay_antel` corre dos pases: el baseline y otro con
`--alloc 32768=1024 --alloc 32770=1026`.

Baseline, sin alloc-id:

- 25 tramas, device `0x0A`, bit AR, longitud baseline 40. El codec
  respondió éxito en las 25. Orden:
  `2 45 268×3 266×2 130×2 84×3 47×4 171×6 11 134×2`. No hay clase 262.
- Ioctl envueltos: 46, rechazados: 0. El tope es 256 escrituras por
  ventana. El objeto GPE vive dentro de `omcid_main`, así que este
  reporte no separa escrituras de sync. Los dos Set de la 134 no suman
  ioctl: el log dice `almacén; no aplica GPE`.
- GEM 276 (internet, VID 10) gpix 0, dirección 3. GEM 277 (voz, VID 111,
  PCP 5) gpix 1, dirección 3. GEM 4095 (multicast) gpix 2, dirección 2.
- BP 0 y 1: tipo GPE 2 (mapper), puntero 0 y 1, learning, color 3, umc
  flood disable, filtros 0 y 1. BP 2: tipo 3 (GEM multicast), puntero 2,
  sin learning. BP 3: tipo 0 (UNI), puntero LAN 0, color 1. Límite 1023
  en los cuatro. Bridge 0. BP 4 no se escribe: este pase no pasa `--voice-bp`.
- DS GEM: bp 1, 0 y 2; interworking 6; unicast con cola DS offset 7;
  multicast sin cola; `exception_profile` 5 en las tres palabras y en el
  ioctl ANI. US: colas 7 y 18, marking 1, `exception_profile` 5; el gpix 2
  no tiene fila US.
- Bridge: slots 3, 127, 127, 127, 0, 1, 127 y flood 49 (`0x31`).
- VLAN 111 en el índice 32 y VLAN 10 en el 36. Filtros 0 y 1 con
  pass-on-match, máscara `0x0fff`, `untagged_drop_enable` 1 y esas bases.
- Extended VLAN: 4 reglas US en base 0, 3 DS en base 64, TPID `0x8100`, y
  una regla DS que filtra VID exterior 10. LAN 0 con ext-VLAN de entrada
  y salida.
- Mapper 0: PCP 5 → gpix 1, el resto vacío, unmarked 1. Mapper 1: PCP 0 →
  gpix 0, el resto vacío.
- Ningún `TCONT_SET` ni camino plano.

Con alloc-id de ejemplo (no son los de Antel):

- 27 tramas. Las dos de más respecto del baseline son Set de la clase
  262, instancias `0x8000` y `0x8002`, antes del bridge. Orden:
  `2 262×2 45 268×3 266×2 130×2 84×3 47×4 171×6 11 134×2`.
- Ioctl envueltos: 50, rechazados: 0.
- T-CONT 0: alloc-id 1024, EPN 0, scheduler 93, colas 0..7. La cola 7 del
  GEM 276 cae en ese bloque.
- T-CONT 2: alloc-id 1026, EPN 2, scheduler 95, colas 16..23. La cola 18
  del GEM 277 cae en ese bloque. `pre_egress_port` 127. No se toca el
  T-CONT 1.

La imagen cruda del pmapper en `/proc` no se comparó bit a bit. Los
contadores de tráfico de los BP tampoco. `uuc_flood_disable`,
`port_state`, `forwarding_method`, medidores y filtros MAC quedan en 0
porque la estructura nace en cero; en la captura también están en 0, y el
test no los afirma uno por uno. BP 5 no se escribe: en fábrica es la fila
vacía (`valid=0`, límite 65535).

## Diferencias

| Campo | Fábrica | Nuestro | Clase |
| --- | --- | --- | --- |
| BP 4 de voz interna | `valid=0` | ausente, salvo `--voice-bp` | cerrado |
| `ingress_untagged_drop` / `egress_untagged_drop` (BP 0..3) | 1, 1, 0, 0 los dos | `untagged_drop_enable` 1 en los filtros 0 y 1; BP 2 y 3 sin filtro | cerrado, ver nota |
| `umc_flood_disable_ipv6` (BP 0..3) | 1, 1, 1, 0 | sin campo en 4.5.0 | no mapeado |
| `association_count` (BP 0..3) | 3, 1, 0, 1 | 0, no se programa | esperable |
| bridge del proc, slot 6 y flood | slot 6 = 4, flood 113, celda bp4 en blanco, CLI del BP 4 `valid=0` | slot 6 = 127, flood 49 | documentado, no se reproduce |
| DS gpix 1, `bridge_port_index0` del proc | 4 | 0 (igual que el ioctl tbl25) | esperable |
| `exception_profile` en la palabra DS | 5, 5, 5 | 5, 5, 5, y el ioctl ANI también | cerrado |
| `exception_profile` en la palabra US | 5, 5 | 5, 5 | cerrado |
| índice de FID | 1, 2 | el fake solo ve el orden de alta (VID 111, luego 10) | esperable |
| camino del T-CONT | colas 7 y 18 en el volcado US | con alloc de ejemplo, cola 7 en EPN 0 / scheduler 93 y cola 18 en EPN 2 / scheduler 95 | cerrado en el pase `--alloc` |

No quedó ninguna diferencia clasificada como bug nuestro.

El proc y el ioctl de la misma captura no coinciden en el BP del gpix 1
(4 contra 0). El gpix 0 y el multicast sí coinciden entre las dos
capturas. Se toma el ioctl como referencia. No hay que mover el mapeo de
`gpe.c` para seguir el proc.

`association_count` es el contador de MACs aprendidas en el momento de la
captura, no un valor que la OLT escriba. El índice de FID lo asigna el
driver al dar de alta; el 0 de fábrica está vacío.

La celda bp4 del proc de bridge está en blanco. El parser del test guarda
un 0 cuando la celda está vacía, y 0 es también el índice del primer
mapper, así que esa columna no prueba el contenido de la celda. El modelo
que se afirma es el del motor (slot 4 = BP 0).

## Cerrado en replayfix

1. `exception_profile` queda en 5 en la palabra DS (las tres filas,
   multicast incluido) y en la palabra US (276 y 277). El ioctl
   `FIO_GPE_ANI_EXCEPTION_CFG_SET` sigue en 5/5. No se pudo ver en el
   stick cuál de los dos consume el PE; se escriben los dos, que es lo
   que la captura de fábrica muestra por separado (palabra del proc e
   ioctl ANI).
2. Drop de untagged. El CLI 7.5.3 imprime `ingress_untagged_drop` y
   `egress_untagged_drop` en la palabra 3 del BP. En `gpe_bridge_port_table`
   de 4.5.0 esos nombres no existen: el bit 2 de esa palabra vieja cae
   sobre `local_switching_enable` y el bit 7 sobre `meter_egress_enable`.
   No se copian. El equivalente que sí está en 4.5.0 es
   `untagged_drop_enable` de la tabla de tagging filter (el proc 4.5.0 lo
   imprime; el de fábrica 7.5.3 ya no tiene esa columna). El motor lo pone
   en 1 cuando la ME 84 trae forward operation `0x10`, el único modo con
   entradas que acepta. En el volcado eso es el filtro de los BP 0 y 1.
   Ingreso y egreso apuntan al mismo filtro, y en fábrica los dos drops
   valen lo mismo. Los BP 2 y 3 no tienen filtro activo y en fábrica los
   drops están en 0. El replay afirma el índice y el enable de ingreso y de
   egreso de los BP 0..3 (0/1, 1/1, 0/0, 0/0). `umc_flood_disable_ipv6`
   (1, 1, 1, 0, también en el BP 2 que no dropea untagged) no tiene campo
   en 4.5.0: no se inventa.
3. BP 4. `omci_gpe_new` deja la voz apagada. El daemon la prende sólo con
   `--voice-bp` (`omci_gpe_arm`). UCI `omcid.main.voice_bp` (default 0) o
   `gpon_voice.settings.voice_bp`: cualquiera de los dos en 1 agrega el
   flag. El paquete gpon-voice no trae esa opción; ausente es 0. No se
   infiere de `device=host` ni de la VLAN 111. Sin `--gpe-apply` el flag
   no crea el BP: no hay motor. En un respawn sin el flag, si el proceso
   anterior dejó el BP 4 o el LAN 4 en `valid=1`, se leen y se escriben
   en 0. Si ya están en 0 no se reescribe (dos lecturas, cero escrituras).
   Si el GET del BP falla se intenta igual el LAN; si el GET del LAN falla
   no se inventa una fila en cero. El slot de bridge que todavía apunte al
   BP 4 no se toca en ese barrido: lo baja la conciliación siguiente, con
   la voz apagada. El proc de fábrica tiene el slot 6 = 4 y flood 113, con
   el CLI del BP 4 en `valid=0`: es el resto del script manual de voz
   (`mec 47 259`), no la provisión OMCI de la OLT. No se reproduce ese
   slot colgado. El MIB reset siempre escribe en el log las dos líneas de
   voz interna; no significan que se haya programado el BP 4. La ME 134
   tampoco lo crea.
4. Alloc-id. Sigue sin estar en el volcado y no se inventa el de Antel.
   `make test` corre un segundo pase con 1024 para el ME `0x8000` y 1026
   para el ME `0x8002`. El GEM 276 (cola 7) queda en el camino del T-CONT
   0 (EPN 0, scheduler 93, base de cola 0, 8 colas) y el GEM 277 (cola 18)
   en el del T-CONT 2 (EPN 2, scheduler 95, base 16). Sin `--alloc` el
   baseline no escribe T-CONT.

## Revisión del camino de replay

1. `--frames` acepta `--gpe-apply`, `--gpe-max-writes`, `--gpe-window` y
   `--device`. El test entra por `omcid_main` con esos flags y, aparte,
   ejecuta el binario sin envolver. Sin el flag no hay ioctl. Con el flag
   y sin dispositivo el proceso sale 0 y alguna respuesta OMCI falla, que
   es la prueba de que el motor quedó enganchado.
2. La ME 134/0 entra en las tramas temporales. Dos Set, atributos
   escribibles 0, 2, 3, 4, 5, 6 y 7, todos en cero en este volcado. El
   atributo 1 (MAC) es solo lectura en `classes.c`; no se copia a la
   trama, a stderr ni al repo. El CLI de fábrica marca esa MAC como RW.
   No se cambia el codec: el valor no puede entrar al árbol y un Set de
   un atributo no escribible haría fallar la trama entera. El atributo 15
   no está en el volcado y no se inventa. El set no programa el GPE.
3. La comparación con fábrica exige que las dos capturas se abran y traigan
   filas: al menos tres GEM, los BP 0..3, una fila DS y una US. Si faltan
   los archivos, o si se abren vacíos (`/dev/null`), la columna no se
   presenta como fábrica y la última línea dice `skipped`. Un `ok` contra
   el modelo fijo no cuenta como comparación. El pase lo reejecuta el
   propio binario.
4. El pase `--alloc` ya estaba en esta rama. El hallazgo citaba el test
   de la rama `replay` de antes del merge. No se reabrió: el segundo pase
   sigue exigiendo la cola 7 en el T-CONT 0 y la cola 18 en el T-CONT 2.
5. El descarte de untagged de egreso. Además del bit del filtro y del
   puntero de ingreso, el replay exige `tagging_filter_egress` y
   `tagging_filter_egress_enable` de los BP 0..3. La fila
   `bp.egress_untagged_drop` falla si el BP 0 o el 1 no apuntan a ese
   filtro o lo tienen apagado.
6. `--voice-bp` y el respawn. `phase1b_gpe` prende la voz con
   `omci_gpe_arm`, muestra que un sync con `have` vacío no baja el BP 4
   heredado, y que el arm de respawn sin voz escribe `valid=0` en el BP 4
   y el LAN 4. Con la voz pedida no los toca. En frío no hay ioctl. El
   init agrega el flag y reinicia si cambia.

## Qué no se verificó en hardware

- No hubo ssh, serie, netns ni flash. El ioctl del pase que compara es el
  falso del test. El binario sin envolver, con `--gpe-apply` y sin
  `--device`, usa un fd -1. No se abrió `/dev/onu0`. No se compiló el
  árbol OpenWrt.
- No se vio qué responde el stick si la OLT manda un Set de la MAC de la
  ME 134. El codec la deja solo lectura. El atributo 15 no está en el
  volcado.
- No se vio si el PE 4.48 usa la palabra `exception_profile`, el ioctl ANI,
  o los dos. Se escriben los dos con 5.
- No se vio el bit `untagged_drop_enable` ni
  `tagging_filter_egress_enable` en un `/proc` 4.5.0 del stick: la captura
  de fábrica es el CLI 7.5.3, que ya no imprime esa columna del filtro.
- No se vio en el stick el `--voice-bp` ni el barrido de respawn que pone
  `valid=0` en el BP 4 y el LAN 4. El slot de bridge heredado no se
  reescribe en ese barrido; queda para la conciliación siguiente.
- El alloc-id real de Antel no está en el volcado. 1024 y 1026 son de
  ejemplo. El baseline de producción sigue en `0x00ff` hasta que la OLT
  mande el valor.
- El orden de gpix asume que el driver entrega el primer índice libre, que
  es lo que hace el falso. Un driver que reutilice o reordene no se vio.
- No se comparó la imagen de 12 bytes del pmapper en `/proc`.
- `make -C omcid-libre test` entero, fuzz incluido, salió 0 en el host.
