# gpon-identity

Backend de V10: identidad efectiva del ONU (fábrica + overrides UCI) en
`/var/run/gpon/identity`. El contrato para el driver y el omcid está en
`CONSUMERS.md`. GPL-2.0-only.

## Por qué C11

El programa es un filtro corto: leer entorno, validar, escribir un archivo.
No hay loop de eventos. C11 deja la validación y el merge en funciones puras,
testeadas en x86 con ASan/UBSan (`make -C gpon-identity/tests test`) sin
rootfs de OpenWrt. ucode no da ese sanitizer sobre el parser, y el secreto
PLOAM no puede depender de un lenguaje que no se prueba así. El binario solo
enlaza libc; `fw_printenv` y `uci` se invocan como procesos.

## START=09

`/etc/init.d/boot` es `START=10` y ahí corre `/sbin/kmodloader`. Si los
módulos GPON pasan a autoload, cargan en ese punto. En la imagen de fábrica
el ONU subía en `START=61` (óptico en 60). `09` es el último índice antes de
ambos. El script crea `/var/run/gpon` porque `boot()` recién crea `/var/run`
en `START=10`, y escribe el archivo **antes** de volver: el oneshot de procd
no alcanzaría a terminar antes de `S10boot`.

procd deja un `sleep` registrado para que un `uci apply` o `commit` de
`gpon` dispare `reload` (un proceso que ya salió pierde el trigger). BusyBox
no tiene `sleep infinity`.

`reload` reescribe el archivo y después manda `HUP` a omcid (`procd_send_signal`,
en `gpon-identity.init`). omcid también tiene `procd_add_reload_trigger` sobre
`gpon` (`omcid.init`): ese reload no cambia el argv, así que también es un
HUP. procd no ordena los dos reloads; el HUP de gpon-identity sale con el
archivo ya reemplazado. El tick de omcid (1 s) relee igual si el otro HUP
llegó antes. Si cambió `serial`, `ploam_password` o `registration_id`, este
paquete loguea `re-ranging required: … changed; not triggered` y **no** apaga
el GTC. El hook del driver todavía no existe. Quien re-ranguea es omcid, en
el HUP. Un cambio de atributo OMCI (vendor, versiones, ME 7) no pide
re-ranging: entra en el próximo MIB upload.

## Dónde está la fábrica

Se lee en runtime. Nada de esto se copia a UCI.

| Campo | Origen |
|---|---|
| `serial` | U-Boot `ont_serial`, y si esa clave no está, `nSerial` (4 letras + 8 hex; el hex se normaliza a mayúsculas). `gSerial` se ignora: en los sticks revisados es el serial de módulo, igual a `nSerial` (en el stick 2 solo cambia la caja del hex), mientras que `ont_serial` del de producción es otro valor. El `sys.sh` de fábrica programa el PLOAM desde `ont_serial` hacia UCI `gpon.ploam.nSerial` y no lee `gSerial`. Una `ont_serial` presente pero inválida no cae a `nSerial`. |
| `ploam_password` | U-Boot `ont_password`, y si esa clave no está, `nPassword`. Mismos formatos (ASCII 1–10, 20 hex, o diez `0xHH`); el archivo queda en 20 hex minúsculas. Si no está ninguna de las dos, la clave se omite. Diez `0x00` no es "sin password": fábrica no lee `nPassword` del env (`sys.sh` sólo copia `ont_password` si el string no está vacío) y, si esos bytes están en UCI, `onu gtccs` los programa. El driver los copia sin mirar si son cero. El default UCI de fábrica es `0x30`×10, otro valor, no una omisión. |
| `registration_id` | U-Boot `registration_id`. No se usa `omci_loid` / `omci_lpw` (LOID, otro mecanismo). |
| `vendor_id` | U-Boot `vendor_id`, si existe. |
| `hw_version` | U-Boot `hw_version`, si no `ont_version`. |
| `equipment_id` | U-Boot `equipment_id`. |
| `omcc_version` | U-Boot `omcc_version`. |
| `sw_version0` / `sw_version1` | `image0_version` / `image1_version`. |
| `sw_committed` | `committed_image` (`0` o `1`). |
| `sw_active` | Partición MTD `"image1"` → slot 0 está corriendo (el bootloader renombra el slot booteado a `linux`); `"image0"` → slot 1. Si no es decisivo, igual a `sw_committed`. |
| `sw_valid0` / `sw_valid1` | `image0_is_valid` / `image1_is_valid` (`0` o `1`). Sólo se leen. Si la variable falta o no es `0`/`1`, el archivo lleva `0`. Un override UCI vacío no pisa ese valor. No hay campo en LuCI. |
| MACs | `ethaddr` del env, o si no está el de `/proc/cmdline`. `mac_lct` = base; `mac_host` = base con el 5.º octeto + 2 (mod 256), como `falcon_mac_get`. |

`vendor_id`, `hw_version`, `equipment_id` y `omcc_version` no son claves
por-unidad en el env de fábrica: la imagen vieja los elegía en el init según
`target` y los escribía en `sys.mib`. Esa tabla no se embebe. Si el env no
tiene la clave, el archivo omite el campo; UCI puede overridearlo.

`/etc/fw_env.config` se genera solo si no existe, desde la partición
`u-boot-env` (también `uboot_env` o `Env`): dos env de 64 KiB en offsets
`0x0` y `0x40000` para mtd1 de 512 KiB, con sector de borrado de 64 KiB.
El CRC big endian de ambas copias del dump del stick 2 valida este layout.
`uboot-envtools` no trae entrada para `falcon-sfp`. El archivo permite a
`fw_printenv` leer el env; también habilitaría `fw_setenv` si la partición
fuera escribible en otra variante. `gpon-identity` nunca escribe el env y
la variante del stick 2 conserva `u-boot-env` read-only en el DTS (`alt-0006`).

Un override UCI vacío significa fábrica. Uno inválido (longitud o charset) se
ignora, se loguea el nombre del campo y se conserva la fábrica. La contraseña
nunca va al log. `--json` la enmascara como `********`.
Si falla la lectura de `fw_printenv`, el arranque/reload no reemplaza el
archivo de identidad previo; el init informa el fallo. `--json` y
`--mac-lines` pueden seguir mostrando overrides UCI sin fábrica.

## MACs y netifd

`mac_host` / `mac_lct` en UCI, si están seteadas y son MAC unicast no cero,
van a `option macaddr` de secciones **`device`** de netifd (no de la
`interface`): `lct0` -> `network.gpon_identity_lct0` (`name lct0`, se crea si
falta; `network.lct` sigue con `device lct0`, nunca un bridge) y `host` ->
la sección 8021q `host.111` de gpon-voice (la MAC que ve el DHCP de Antel) o
una `device` llamada `host`. Lo hacen el init (`START=09`), el uci-defaults,
el uci-defaults de gpon-voice (al crear `host.111`) y el hotplug `iface`.
Primer boot: si `/etc/config/gpon` ya trae `mac_lct` en la imagen, rige desde
el primer arranque (todo se commitea antes de netifd S20). En runtime la MAC
nueva rige en el siguiente ifup del device; este paquete no recarga la red
(cambiar la MAC de `lct0` corta la sesion: hacerlo desde consola o con un
`ifup lct` deliberado). Si la opción está vacía no se toca `network`.
La sección lleva `_gpon_identity_macaddr` para identificar la opción
gestionada; al vaciar el override se quita `macaddr` solo si todavía coincide
(y se borra `gpon_identity_lct0`). Test: `tests/apply-macs.sh` (stub de uci).

## Compilar

```
make -C gpon-identity/tests test
make package/feeds/falcongpon/gpon-identity/compile -j20 V=s
```

El segundo, desde el árbol OpenWrt 25.12.
