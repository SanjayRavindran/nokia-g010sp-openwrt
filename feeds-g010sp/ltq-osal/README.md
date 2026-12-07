<!-- SPDX-License-Identifier: GPL-2.0-only -->
# ltq-osal

Reemplazo de cabeceras IFXOS usado por los módulos kernel GPON de Falcon. La API se dedujo únicamente de las referencias en `../oss/gpon_onu_drv` y `../oss/gpon_optic_drv`, ambos con código fuente GPL/BSD; no se consultó `lib_ifxos` ni los paquetes excluidos. Los headers son `static inline` y se instalan en `staging_dir/target-*/usr/include` con los nombres originales. No hay módulo OSAL que cargar.

Las rutas de evidencia son las de los drivers GPL de este feed (`gpon-onu-drv/`, `gpon-optic-drv/`), que son los que se compilan. Los mismos símbolos están en `../oss/`. Las referencias a código de simulación se indican aparte.

| Símbolo | Firma/semántica deducida e implementación | Evidencia GPL |
|---|---|---|
| `IFX_SUCCESS`, `IFX_ERROR`, `IFX_NULL` | `0`, `-1`, `NULL`; estados comparados o marcador de puntero | `gpon_optic_drv/src/drv_optic_common.c:2405`; `gpon_onu_drv/src/drv_onu_base.c:727`; `gpon_optic_drv/src/drv_optic_cli_misc.c:265` |
| `IFXOS_mutex_t` | `struct mutex` embebido en estructuras de control | `gpon_optic_drv/src/drv_optic_common.h:262`; `gpon_onu_drv/src/drv_onu_api.h:405` |
| `IFXOS_MutexInit` | `int (*lock)`; `mutex_init`, retorna éxito | `gpon_optic_drv/src/drv_optic_common.c:2394` |
| `IFXOS_MutexGet` | `int (*lock)`; `mutex_lock` (no interrumpible; siempre IFX_SUCCESS) | `gpon_optic_drv/src/drv_optic_mpd.c:482`; `gpon_onu_drv/src/drv_onu_common.c:269` |
| `IFXOS_MutexRelease` | `void (*lock)`; `mutex_unlock` | `gpon_optic_drv/src/drv_optic_mpd.c:636` |
| `IFXOS_MutexDelete` | `int (*lock)`; `mutex_destroy`, retorna éxito | `gpon_onu_drv/src/drv_onu_linux.c:2018`; `gpon_onu_drv/src/drv_onu_devio.c:503` (simulación: retorno utilizado) |
| `IFXOS_event_t` | `wait_queue_head_t` más señal binaria atómica | `gpon_optic_drv/src/drv_optic_common.h:957` |
| `IFXOS_EventInit` | `int (*event)`; inicializa cola y señal | `gpon_optic_drv/src/drv_optic_cal.c:1954` |
| `IFXOS_EventWait` | `int (*event, milliseconds, NULL)`; evento binario auto-reset. Timeout distinto de 0: espera interrumpible, éxito si hubo `WakeUp`, error si vence o hay señal. Timeout 0: no duerme (éxito sólo si ya estaba señalado). El tercer argumento se ignora. Si el hilo IFXOS está en shutdown, vuelve `IFX_ERROR` sin consumir la señal | `gpon_optic_drv/src/drv_optic_common.c:1210`; `gpon_optic_drv/src/drv_optic_cal.c:1970` |
| `IFXOS_EventWakeUp` | `void (*event)`; marca señal y despierta un consumidor | `gpon_optic_drv/src/drv_optic_mm.c:927`; `gpon_optic_drv/src/drv_optic_common.c:2488` |
| `IFXOS_EventDelete` | `int (*event)`; sin recurso dinámico que destruir | `gpon_optic_drv/src/drv_optic_cal.c:1959` |
| `IFXOS_ThreadParams_t` | estructura con `unsigned long nArg1, nArg2`; sólo se lee `nArg1` en kernel | `gpon_onu_drv/src/drv_onu_common.c:289`; `gpon_optic_drv/src/drv_optic_common.c:1191` |
| `IFXOS_ThreadCtrl_t` | contexto con `task_struct *`, entrada y parámetros | `gpon_onu_drv/src/drv_onu_api.h:407`; `gpon_optic_drv/src/drv_optic_common.h:960` |
| `IFXOS_ThreadInit` | `int (*ctrl, name, entry, stack, priority, arg1, arg2)`; `kthread_create` + `wake_up_process`. Stack y prioridad se ignoran. El bloque debe estar a cero. Error si ese bloque todavía tiene un hilo vivo | `gpon_onu_drv/src/drv_onu_ploam.c:2052`; `gpon_optic_drv/src/drv_optic_common.c:2406` |
| `IFXOS_ThreadShutdown` | `int (*ctrl, timeout_ms)`; no lo llama el GPL de GPON. Pide parada, despierta la espera del hilo y espera la completion de salida. No libera el `task_struct`. Timeout 0 no duerme | Sin call site GPL en los dos drivers; lo usa `ThreadDelete` |
| `IFXOS_ThreadDelete` | `int (*ctrl, timeout_ms)`; `Shutdown` y, sólo si `entry` ya volvió, suelta la referencia del hilo. Si vence el plazo devuelve error y no toca los recursos que el hilo usa | `gpon_optic_drv/src/drv_optic_common.c:2480`; `gpon_optic_drv/src/drv_optic_common.c:2489`; `gpon_onu_drv/src/drv_onu_linux.c:2025` |
| `IFXOS_drvSelectQueue_t` | `wait_queue_head_t`, compatible con `poll_wait` | `gpon_onu_drv/src/drv_onu_linux.c:470`; `gpon_optic_drv/src/drv_optic_linux.c:548` |
| `IFXOS_DrvSelectQueueInit` | `void (*queue)`; `init_waitqueue_head` | `gpon_onu_drv/src/drv_onu_common.c:655` |
| `IFXOS_DRV_SEL_WAKEUP_TYPE_RD` | único tipo observado, usado como etiqueta de lectura | `gpon_optic_drv/src/drv_optic_common.c:1764` |
| `IFXOS_DrvSelectQueueWakeUp` | `void (*queue, type)`; `wake_up_interruptible`; único tipo observado es lectura | `gpon_onu_drv/src/drv_onu_common.c:278` |
| `IFXOS_MemAlloc` | `void *(size_t)`; `kvmalloc(GFP_KERNEL)`, NULL ante fallo, memoria sin inicializar | `gpon_onu_drv/src/drv_onu_linux.c:364`; `gpon_onu_drv/src/drv_onu_common.c:651` (inicialización posterior); `gpon_optic_drv/src/drv_optic_goi.c:238` |
| `IFXOS_MemFree` | `void (pointer)`; `kvfree` | `gpon_optic_drv/src/drv_optic_goi.c:230` |
| `IFXOS_MSecSleep` | `void (milliseconds)`; `msleep` | `gpon_onu_drv/src/drv_onu_lan.c:426` |
| `IFXOS_ElapsedTimeMSecGet` | `unsigned int (ref)`; `(ktime_get() en ms - ref) mod 2^32`. El único caller pasa 0 y guarda el sello. Reloj monotónico, no wall ni boottime | `gpon_onu_drv/src/drv_onu_ploam.c:1968` |
| `IFXOS_SNPrintf` | alias a `snprintf`; sólo rama no kernel de ONU | `gpon_onu_drv/src/drv_onu_api.h:319-329` |
| `IFXOS_CRLF` | `"\n"` por defecto; el driver redefine su propio valor | `gpon_onu_drv/src/drv_onu_debug.h:34-35` |

## Headers incluidos

| Header | Evidencia de inclusión y alcance |
|---|---|
| `ifxos_mutex.h` | `gpon_optic_drv/src/drv_optic_common.h:21`; `gpon_onu_drv/src/drv_onu_api.h:38` |
| `ifxos_event.h` | `gpon_optic_drv/src/drv_optic_common.h:25` |
| `ifxos_thread.h` | `gpon_onu_drv/src/drv_onu_api.h:39` |
| `ifxos_select.h` | `gpon_optic_drv/src/drv_optic_common.h:29` |
| `ifxos_memory_alloc.h` | `gpon_onu_drv/src/drv_onu_linux.c:96` |
| `ifxos_time.h` | `gpon_onu_drv/src/drv_onu_ploam.c:11` |
| `ifxos_device_io.h` | `gpon_optic_drv/src/drv_optic_linux.c:94`; no se invoca símbolo propio de ese header en kernel |
| `ifxos_debug.h` | `gpon_onu_drv/src/drv_onu_api.h:37`; no se invoca símbolo propio en kernel |
| `ifxos_std_defs.h` | `gpon_optic_drv/src/include/drv_optic_std_defs.h:22` (rama no kernel); `gpon_onu_drv/src/include/drv_onu_std_defs.h:130` (rama no kernel) |
| `ifxos_print_io.h` | `gpon_onu_drv/src/drv_onu_api.h:41` (rama no kernel) |

`gpon_onu_drv/netdev` y `gpon_onu_drv/led-trigger` no contienen referencias `IFXOS_*` ni incluyen headers `ifxos_*.h`.

Las macros `_IFXOS_IO*` y sus constantes están **definidas en los headers GPL del driver**, por ejemplo `gpon_onu_drv/src/include/drv_onu_devio.h:71-130` y `gpon_optic_drv/src/include/drv_optic_devio.h:81-124`. No se duplican aquí. `IFXOS_BlockAlloc/BlockFree` son alias locales a memoria en las ramas de simulación (`gpon_onu_drv/src/drv_onu_devio.c:53-54`); `IFXOS_LIBRARY_USED` es una marca local de debug condicional (`gpon_onu_drv/src/drv_onu_debug.h:24`). Ninguno requiere implementación kernel en OSAL.
