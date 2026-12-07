# Contrato de `/var/run/gpon/identity`

Lo escribe `gpon-identity` (init `START=09`, antes de que `kmodloader` pueda
cargar módulos GPON) y en cada `reload`. El driver ONU y el omcid son los
consumidores. LuCI no lee este archivo: usa `gpon-identity --json`.
Si falla la lectura del entorno de fábrica, no se reemplaza el archivo
anterior; en el arranque inicial el archivo queda ausente y el driver debe
posponer ranging.

## Archivo

| | |
|---|---|
| Path | `/var/run/gpon/identity` |
| Directorio | `/var/run/gpon`, modo `0755` |
| Modo | `0600` (solo root). El password PLOAM está adentro. |
| Codificación | UTF-8 / ASCII, LF, sin BOM |
| Forma | Una línea `clave=valor` por campo presente. Sin espacios alrededor de `=`. Sin comentarios. Sin línea en blanco. Termina en LF si hay al menos una clave. |
| Orden | El de la tabla de abajo. |
| Reemplazo | Atómico (`rename` sobre un temporal del mismo directorio). |
| Clave ausente | El consumidor **no** pisa su valor actual ni inventa uno. Ausente no es cadena vacía. |
| Valor | Una sola línea. Se parte en el **primer** `=`. El valor puede contener `=` más adelante. No contiene LF ni CR. |

Ejemplo ficticio (no es un equipo real):

```
serial=ABCD12345678
ploam_password=31323334353637383930
vendor_id=ABCD
hw_version=HW-1
equipment_id=EXAMPLE-STICK
omcc_version=a0
sw_version0=IMG0
sw_version1=IMG1
sw_active=1
sw_committed=1
sw_valid0=1
sw_valid1=0
mac_host=02:00:00:00:02:10
mac_lct=02:00:00:00:00:10
```

`ploam_password` de ese ejemplo es el ASCII `1234567890` en hex, con padding
de ceros solo si el ASCII era más corto. Diez bytes `0x31`…`0x30`.

## Claves

| Clave | Presente cuando | Valor |
|---|---|---|
| `serial` | Hay serial de fábrica válido o override UCI válido | Exactamente 12 caracteres: 4 letras `A–Z` + 8 hex `0–9A–F`. |
| `ploam_password` | Hay password de fábrica o override válido | Exactamente 20 hex **minúsculas**: 10 bytes. ASCII de fábrica/UCI más corto se rellena con `0x00` a la derecha. |
| `registration_id` | Hay registration id válido | Exactamente 72 hex minúsculas: 36 bytes, mismo padding `0x00`. |
| `vendor_id` | Hay vendor id válido | 1–4 ASCII imprimibles (`0x20–0x7e`). Sin padding en el archivo. `ZM` es válido. |
| `hw_version` | Hay versión de hardware válida | 1–14 ASCII imprimibles. Sin padding. |
| `equipment_id` | Hay equipment id válido | 1–20 ASCII imprimibles. Sin padding. |
| `omcc_version` | Hay OMCC válido | Exactamente 2 hex minúsculas (un byte). `0xA0` y `a0` se escriben `a0`. |
| `sw_version0` | Versión de la imagen 0 | 1–14 ASCII imprimibles. Instancia 0 de ME 7. |
| `sw_version1` | Versión de la imagen 1 | Igual, instancia 1. |
| `sw_active` | Se sabe qué slot booteó | `0` o `1`. |
| `sw_committed` | `committed_image` del env, o override | `0` o `1`. |
| `sw_valid0` | El env se pudo leer | `0` o `1`. Es `image0_is_valid`. Si esa variable falta o no es `0`/`1`, se publica `0` (y el nombre se loguea si el token era inválido). |
| `sw_valid1` | Igual, imagen 1 | `image1_is_valid`. Misma regla. |
| `mac_host` | Hay MAC efectiva del host | `hh:hh:hh:hh:hh:hh` en minúsculas. |
| `mac_lct` | Hay MAC efectiva de lct | Igual. |

`mac_host` y `mac_lct` están en el archivo para diagnóstico. **No** se
programan desde acá: van por netifd, en secciones `device` (no `interface`):
`lct0` en una sección `device` con `name lct0` (`gpon_identity_lct0`, creada
por `apply-macs.sh` si falta) y `host` en la sección 8021q `host.111` de
gpon-voice (o una `device` llamada `host`). Solo se aceptan MAC unicast y no
cero (el bit multicast del primer octeto y `00:..:00` se rechazan, también
las de fábrica). El driver y el omcid ignoran esas dos claves.

## Driver ONU (PLOAM, al arrancar)

Leer el archivo **antes** de habilitar el GTC. Si el archivo no existe, no
inventar serial ni password: no arrancar el ranging.

`serial` → 8 bytes en `struct gtc_serial_num.serial_number` /
`FIO_GTC_SERIAL_NUMBER_SET`:

| Bytes | Contenido |
|---|---|
| 0–3 | Los 4 caracteres vendor, ASCII (`serial[0..3]`) |
| 4–7 | Los 8 hex de `serial[4..11]` decodificados (byte 4 = `serial[4..5]`, etc.) |

`ABCD12345678` → `41 42 43 44 12 34 56 78`.

`ploam_password` → 10 bytes en `struct gtc_password.password` /
`FIO_GTC_PASSWORD_SET`, y el mismo buffer en `struct gtc_cfg.password` cuando
se arma `FIO_GTC_CFG_SET`. Decodificar los 20 hex. No loguear esos bytes.
`FIO_GTC_CFG_SET` admite esos bytes antes de `gpe_init` (está en
`PRE_GPE_INIT_COMMANDS`, como el `gtccs` de fábrica). `FIO_GTC_PASSWORD_SET`
no: el driver contesta `GPE_NOT_INITIALIZED` y no ejecuta `gtc_password_set`.
Esa función no valida largo ni contenido (`size_in` = 10, `memcpy`, OK).
omcid manda el ioctl de password después de `gpe_init`. Diez `0x00` se
publican y se programan; no son clave ausente.
No copiar `registration_id` ahí: son 36 bytes (G.987) y el campo de hardware
G.984 es de 10.

Si `serial` o `ploam_password` no están en el archivo, no pisar el registro
que el hardware ya tenga y no sintetizar un serial (el firmware viejo usaba
un prefijo fijo + MAC; este paquete no lo hace).

Cambiar serial o password **después** de haber rangueado exige GTC off/on.
Este paquete no lo hace. En `reload` solo loguea, tag `gpon-identity`, nivel
notice:

```
re-ranging required: serial ploam_password changed; not triggered
```

Los nombres que pueden aparecer, en ese orden y separados por espacio, son
`serial`, `ploam_password` y `registration_id`. El mensaje no incluye los
valores. Cuando exista el hook del driver, ese es el aviso; hasta entonces
no hay ioctl de re-range disparado desde acá.

## omcid (MIB que se anuncia)

Aplicar solo las claves presentes, en el próximo reset/upload de MIB. No
rellenar con ceros un campo ausente. Los cuatro strings de identidad se
rellenan con `0x00` a la derecha hasta el ancho del atributo (vendor id 4,
version 14, equipment id 20, software version 14), como el MIB de fábrica
de prod (`ZM\0\0`, `SFP-P05\0…`, `GPONSTICK\0…`). No con `0x20`. El serial
no es un string: es el layout binario de arriba.

Otras ME del mismo `.ini` (OLT-G 131, cardholder 5, circuit pack 6, remote
debug 158) traen espacios entre comillas como valor literal. La identidad
no las pisa.

| ME | Instancia | Atributo | Ancho | Clave |
|---|---|---|---|---|
| 256 ONT-G | 0 | 1 Vendor id | 4 | `vendor_id` |
| 256 ONT-G | 0 | 2 Version | 14 | `hw_version` |
| 256 ONT-G | 0 | 3 Serial number | 8 | `serial` (mismos 8 bytes que PLOAM) |
| 257 ONT2-G | 0 | 1 Equipment id | 20 | `equipment_id` |
| 257 ONT2-G | 0 | 2 OMCC version | 1 | `omcc_version` |
| 7 Software image | 0 | 1 Version | 14 | `sw_version0` |
| 7 Software image | 1 | 1 Version | 14 | `sw_version1` |
| 7 Software image | 0 y 1 | 2 Is committed | 1 | `1` solo en la instancia `sw_committed`, `0` en la otra |
| 7 Software image | 0 y 1 | 3 Is active | 1 | `1` solo en la instancia `sw_active`, `0` en la otra |
| 7 Software image | 0 | 4 Is valid | 1 | `sw_valid0` |
| 7 Software image | 1 | 4 Is valid | 1 | `sw_valid1` |

`sw_valid0` y `sw_valid1` no son un índice de slot: cada una es el byte de
su instancia. No se deducen de `sw_active`. Si el archivo no trae la clave
(lectura de env fallida, sólo UCI), el omcid no la inventa y el atributo
sigue en el 0 del baseline.

No loguear `ploam_password` ni `registration_id`. `registration_id` no entra en ONT-G /
ONT2-G / ME 7; queda reservado para quien implemente Registration ID G.987.

## Sin fábrica (fw_printenv falla)

Si el env de fábrica no se puede leer pero UCI trae `serial` **y**
`ploam_password` válidos, se escribe igual el archivo con solo lo que viene
de UCI (aviso en syslog `identity from UCI only`). Los campos que no tienen
override ni fábrica quedan **ausentes** (no se inventan; el omcid no debe
rellenarlos con ceros). Lo leído parcialmente de un env fallido se descarta.
Si falta alguno de los dos, no se toca el archivo previo y el driver debe
posponer el ranging.

## `--json` (no es este contrato)

`gpon-identity --json` imprime el mismo merge a stdout y **no** escribe el
archivo. Todas las claves están, con `""` si no hay valor. `ploam_password`
y `registration_id` salen como `********` si hay valor, nunca en hex.
`source` dice `factory` o `uci` solo para claves presentes. `ignored` lista
overrides UCI rechazados. Eso es para LuCI; el driver y el omcid no lo usan.
