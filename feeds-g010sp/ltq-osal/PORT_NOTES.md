<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Notas de port: ltq-osal

Header-only. No exporta símbolos ni instala un `.ko`. Los nombres `ifxos_*.h` /
`ifx_fifo.h` son los que incluyen los drivers GPL. La semántica sale de esos
call sites; no se abrió `lib_ifxos`.

## Hilos

`IFXOS_ThreadDelete` ya no llama a `kthread_stop`. Ese wait no tiene plazo: el
worker de optic puede estar 10 s en `IFXOS_EventWait`, y envolver `kthread_stop`
en otro timer no sirve porque, al vencer, el hilo seguiría usando el control.

- `ThreadInit` crea el kthread parado, publica `task` y después lo despierta.
  Stack y prioridad se siguen ignorando (no hay mapeo seguro; los callers sólo
  pasan constantes).
- Para saber si el wait corre en ese hilo se usa `kthread_func` (exportado) y
  se compara con el wrapper de esta unidad de compilación. `kthread_probe_data`
  no está exportado a módulos y modpost lo rechaza. `Init` y el `EventWait` del
  mismo hilo están en el mismo `.c` en los callers GPL, así que la dirección
  del `static inline` coincide. `kthread_data` sólo se llama después de esa
  comprobación.
- `ThreadShutdown(ctrl, timeout_ms)` pone una bandera de parada, despierta la
  cola del `IFXOS_EventWait` en el que esté bloqueado. NO usa
  `set_notify_signal` (R3a G4-1: `TIF_NOTIFY_SIGNAL` no se limpia nunca en un
  kthread y dejaba `signal_pending` en verdadero: spin al 100 % en un solo
  core si el hilo no salía). Los lazos GPL salen por su bandera de run y el
  timeout de sus waits (ONU: 1 s, optic: 1/10 s). Espera una completion
  que el wrapper señala con `complete_all` cuando `entry` vuelve.
- `ThreadDelete` es ese wait y, sólo con éxito, suelta la referencia del
  `task_struct`. No libera memoria del driver.
- Timeout 0 no duerme. Si `entry` ya volvió, se recoge; si no, error.
- Un timeout distinto de 0 espera como mínimo un jiffy y no se aborta por
  señales. `IFXOS_MSecSleep` (`msleep`) no se corta.

### Contrato del llamador

`IFX_SUCCESS`: `entry` ya retornó y no volverá a tocar el control ni lo que
alcanzaba (el puntero de `nArg1`, eventos, FIFOs, locks). Se puede liberar el
struct que lo contiene.

`IFX_ERROR`: el hilo puede seguir dentro de `entry`. No hay que liberar ese
struct, ni volver a hacer `ThreadInit` sobre el mismo control, ni destruir el
evento en el que pueda seguir dormido. Otro `Shutdown`/`Delete` lo recoge
cuando `entry` salga.

Los drivers ya bajan su bandera (`measure_run`, `worker_run`, `run_worker`) y
despiertan su evento o FIFO antes del `ThreadDelete` (1000 ms optic, 2000 ms
ONU). Eso sigue siendo necesario: el OSAL no conoce esas banderas. El kick sólo
hace que el wait vuelva para que el bucle las vea. `optic_signal_pending()`
también ve `TIF_NOTIFY_SIGNAL` y sale del bucle.

Ningún caller GPL de estos dos drivers llama a `ThreadShutdown`. Existe porque
el wait con plazo tiene que poder comprobarse sin liberar el hilo. El
`ThreadDelete(..., 0)` de `drv_optic_devio.c` está en la simulación, no en
`mod_optic`.

## Eventos

`IFXOS_EventWait` es un evento binario: dos `WakeUp` se fusionan, y un wait con
éxito apaga la señal. Los callers miran después la FIFO o una bandera; no
cuentan wakeups. El tercer argumento sólo aparece como `NULL` y no se escribe.

Timeout 0 no duerme (éxito sólo si ya estaba señalado). No hay ningún call site
compilado en el módulo que pase 0; los de kernel usan 1000 o 10000. Esperar
infinito sería lo inseguro si se pierde el wakeup. Cero coincide con
`wait_event_timeout(0)`.

Si el wait corre dentro de un hilo IFXOS con parada pedida, vuelve
`IFX_ERROR` enseguida y no consume la señal. Así el `ThreadDelete` de 1000 ms
no queda detrás de los 10 s del hilo de medida.

## Tiempo

`IFXOS_ElapsedTimeMSecGet(0)` es el único uso (`drv_onu_ploam.c`): se guarda en
`uint32_t` al cambiar de estado PLOAM y se reporta tal cual. No se resta de
otro sello OSAL en el árbol.

Se devuelve `(ktime_get() en ms - ref) mod 2^32`. Con ref 0, que es lo que
pasa hoy, es el sello monotónico desde el arranque, truncado a 32 bits (~49,7
días). No es reloj de pared (no puede saltar hacia atrás) ni boottime (un
suspend no suma; el otro reloj ONU va por jiffies). El origen exacto de IFXOS
4.5.0 no está en los fuentes GPL.

`IFXOS_MSecSleep` sigue siendo `msleep` (no interrumpible). Lo usan esperas
fijas de MDIO y de supervisión, no el bucle de parada.

## FIFO

Call sites GPL: `Init`, `writeElement`, `peekElement`, `readElement`,
`isEmpty`, `getCount`. El prefijo interno es un `u32` nativo con el `len` del
payload; lo que se devuelve (y lo que el ioctl copia al usuario) empieza
después de esos 4 bytes. El stride es `ALIGN(len+4, 4)`. `count` es el número
de elementos. `used` cuenta también el hueco que se salta al final cuando el
siguiente elemento no entra: se suma al envolver y se resta cuando el consumidor
llega a `wrap_at`. `peek` puede avanzar `tail` sobre ese hueco una sola vez y
no cambia `count`.

`head == tail` no distingue vacío de lleno; el espacio libre sale de `used`.
Al quedar `count == 0` se ponen los índices a cero. Si no, una FIFO vacía con
el head a mitad de buffer rechazaba un elemento que sí cabía en el buffer
completo pero en ninguno de los dos fragmentos. Los buffers GPL son 512 y
4096, múltiplos de 4 y alineados; un start o un size no múltiplo de 4 se
rechaza (un acceso `u32` desalineado en MIPS genera excepción). `len == 0` se
rechaza; las escrituras GPL llevan al menos la cabecera de 8 bytes.

La FIFO no lleva lock. Los productores ya toman el suyo. El `peek` del ioctl
fuera de ese lock, seguido del `read`, es una carrera de los callers GPL (está
en 4.5.0); no se tapa aquí.

El formato binario del IFXOS original sigue sin poder certificarse.

## PORT-TODO

- Stack y prioridad de `ThreadInit`: sin mapeo seguro. `#if 0` junto al punto
  de extensión.
- `module_exit` de ONU y de optic ignora el código de `ThreadDelete` y sigue
  destruyendo locks y dispositivos. Si el hilo no sale en el plazo, eso es un
  use-after-free del caller. Este paquete no puede corregirlo: el hilo sigue
  vivo y el control no se libera. Hay que honrar el error en el driver antes
  de un `insmod`.
- `IFXOS_MSecSleep` no se aborta. Un hilo atascado ahí más que el timeout hace
  fallar `ThreadDelete` a propósito.
- El origen de `ElapsedTimeMSecGet` (monotónico frente a boottime o jiffies)
  no es verificable con los fuentes permitidos. Elegido monotónico; el único
  caller pasa 0.
- Carrera peek/read del ioctl de eventos: está en los drivers, fuera de este
  paquete.

## Compilación

Desde la raíz de OpenWrt, sin `make clean` global, sin `defconfig` y sin tocar
`.config`:

```sh
make package/ltq-osal/clean
make package/ltq-osal/compile V=s -j20
make package/gpon-optic-drv/compile V=s -j20
make package/gpon-onu-drv/compile V=s -j20
```

El `clean` es sólo de este paquete, para que Prepare vuelva a copiar los
headers. Los `.ko` de prueba no se instalan ni se cargan.

La FIFO también se puede correr en x86, sin el kernel del stick:

```sh
gcc -std=gnu11 -Wall -Wextra -Werror \
  -I ltq-osal/test/host-stubs -I ltq-osal/include -I ltq-osal/test \
  ltq-osal/test/fifo_user_test.c -o /tmp/ltq-osal-fifo-test
/tmp/ltq-osal-fifo-test
```

Ese binario cubre wrap, alineación, `used` y el reset al vaciar. El módulo
`osal_compile_test` (kernel 6.12) hace lo mismo y además arranca y para hilos:
salida inmediata, `Shutdown` sin soltar el task, `Delete(0)`, timeout de un
hilo que no sale (no se libera el control) y un hilo bloqueado en
`EventWait` que tiene que despertar antes del plazo. No cargarlo en el stick.

## Correcciones R3a (F3a)

- `IFX_Var_Fifo_peekElement` ya no escribe nada (`ltq_fifo_lookup`); el salto
  del hueco de wrap lo hace solo `readElement`. Así el peek sin lock del
  worker ONU (`drv_onu_common.c`, y el resto de call sites) no corrompe
  `used/tail`. Test de host actualizado.
- `IFXOS_MutexGet` pasó a `mutex_lock` (no interrumpible): una señal sobre
  un ioctl ya no salta en silencio secciones críticas (MPD, close de devs).
