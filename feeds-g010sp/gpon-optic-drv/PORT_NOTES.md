# gpon-optic-drv 4.5.0 → OpenWrt 25.12 / kernel 6.12

Kmod `kmod-gpon-optic`, módulo `mod_optic.ko`. Chip de compilación: Falcon A2x
(`CONFIG_WITH_FALCON_A2X`). Cargó en el stick 2 en modo BOSA; está en AUTOLOAD en la imagen de prueba.

Compilación verificada: ELF32 MIPS big-endian, `mips32r2`,
`license=Dual BSD/GPL`, `vermagic=6.12.112 mod_unload MIPS32_R2 32BIT`.
0 errores y 0 warnings con `CONFIG_WERROR=y` (GCC 14.3.0). El `.ko` del
`build_dir` lleva debug (`-g`); OpenWrt lo strippea al empaquetar.

## Cómo compilar

Requiere `ltq-osal` ya instalado en staging
(`make package/ltq-osal/compile` desde `../openwrt-25.12`).

Desde este feed (no rescanea feeds):

```sh
make -C gpon-optic-drv TOPDIR="$(realpath ../openwrt-25.12)" compile V=s -j20
```

Desde el árbol OpenWrt, si el feed `falcongpon` ya está en `feeds.conf`:

```sh
make package/gpon-optic-drv/compile V=s -j20
```

Salida: `../openwrt-25.12/build_dir/target-mips_24kc_musl/gpon-optic-drv-4.5.0/mod_optic.ko`.

`Build/InstallDev` copia `src/include/*.h` a `usr/include/optic_drv` (ABI ioctl
4.5.0). Eso corre cuando otro paquete depende de este, no en el `compile` pelado.

Defines de Kbuild: `LINUX`, `CONFIG_WITH_FALCON_A2X`, `HAVE_CONFIG_H`.
`__KERNEL__` y `MODULE` los pone el kbuild. `src/drv_optic_config.h` reemplaza
el header de autoconf con los defaults del paquete viejo: CLI, procfs y debug
sí; event logger, remote ONU, remote-only, `OPTIC_SIMULATION` y `OPTIC_LIBRARY`
no. El event logger pediría `el_log_macros.h`, que no tiene licencia.

No se construyen los binarios de usuario `optic` / `otop`. La CLI que queda es
la del módulo (`INCLUDE_CLI_SUPPORT`).

## API de kernel

`drv_optic_linux.c`:

- `init_timer` + `function`/`data` → `timer_setup(..., 0)` (softirq, igual que
  el timer viejo). El índice sale de `timer - optic_timer`.
- `struct file_operations` de proc → `struct proc_ops`
  (`proc_open` / `proc_read` / `proc_lseek` / `proc_release`) y
  `PDE_DATA` → `pde_data`.
- `class_create(THIS_MODULE, "gpon-optic")` → `class_create("gpon-optic")`
  (6.4 sacó el argumento del módulo). `device_create` no cambió.
- `ioremap_nocache` → `ioremap`. En este MIPS, la ventana baja de 512 MB
  uncached devuelve `CKSEG1`, así que el `| KSEG1` que el driver ya hace sobre
  el puntero sigue siendo idempotente. No se tocó el acceso a registros.
- `asm/uaccess.h` → `linux/uaccess.h`. No hay `set_fs` ni `access_ok` en este
  driver. `unlocked_ioctl` ya estaba elegido para `>= 2.6.36`; el inicializador
  GNU viejo (`unlocked_ioctl: optic_ioctl`) lo acepta GCC 14.
- `DEFINE_SEMAPHORE(rw_buf_sem)` → `DEFINE_SEMAPHORE(rw_buf_sem, 1)`. Sigue
  dentro del `#if 0` original.
- `IRQ_LEVEL` no es público en 6.12. Quedó en 0 (`IRQF_TRIGGER_NONE`): no fuerza
  el tipo de disparo de las líneas del ICU. GPIO SD sigue en
  `IRQ_TYPE_EDGE_BOTH`.
- `MODULE_SUPPORTED_DEVICE()` se eliminó. No tenía efecto en runtime.
- `__DATE__` / `__TIME__` del proc `version` se conservan. Kbuild pasa
  `-Wno-date-time` porque 6.12 compila con `-Werror=date-time`.

`drv_optic_common.h` incluye `<linux/sched.h>` antes de los headers de
`ltq-osal`. `ifxos_event.h` expande `wait_event_interruptible_timeout` y
`linux/wait.h` de 6.12 no incluye `sched.h` (`MAX_SCHEDULE_TIMEOUT`,
`schedule_timeout`). No se modificó `ltq-osal`.

`<stddef.h>`: 6.12 ya no agrega `-isystem` del include de GCC (`-nostdinc`).
Kbuild lo vuelve a pasar solo para este módulo. El header instalado no cambia.

`drv_optic_calc.c`: en `optic_calc_fixsetting_need`, el `case`
`OPTIC_TABLETYPE_MPDRESP` caía al `default` que hace `return false`. Se agregó
`break`. Si la calidad no es `OPTIC_TABLEQUAL_INITIAL`, el resultado sigue
siendo `false` (el `return false` de después del `switch`). No cambia tablas,
límites ni el orden de TX.

## Reloj SYS1 (DCDC APD)

`ltq_sys1_membase` existe en `arch/mips/lantiq/falcon/sysctrl.c` y no está
exportado. Desde G8, `src/compat/falcon/sysctrl.h` no hace `of_iomap` del
nodo `lantiq,sys1-falcon`: lee `optic_sys1_dt`, el `reg` "sys1" que mapea el
probe (sección G8). Sigue escribiendo con `ltq_w32` / `ltq_r32` (`__raw_*`).
No se usa `readl`/`writel`: en big-endian invertirían la máscara y tocarían
otro clock.

La secuencia no cambió, es la de `sysctl_activate` / `sysctl_deactivate`:

- activar: máscara a `CLKEN` (0x4), después a `ACT` (0x24), esperar `ACTS`
- desactivar: `CLKCLR` (0x8), después `DEACT` (0x28), esperar a que el bit caiga

`sys1_hw_activate(CLKS_DCDCAPD_EN)` / `sys1_hw_deactivate` en
`drv_optic_ll_dcdc_apd.c` siguen en el mismo lugar (antes del resto del init,
y al salir). Si `optic_sys1_base()` es NULL, `optic_ll_dcdc_apd_init` vuelve
`OPTIC_STATUS_INIT_FAIL` antes del activate y antes de cualquier escritura.
El shim, si igual lo llaman, loguea y no escribe. Ante la duda, no se enciende
desde este módulo.

`sys_gpe_hw_activate(0)` es la única llamada (`drv_optic_ll_sys_gpon.c`).
Máscara 0 no escribe bits; GPE ya lo prende `falcon_gpe_enable()`. Una máscara
distinta de 0 está en `#if 0` y `WARN_ONCE`: `sysctl_membase[SYSCTL_SYSGPE]` no
se exporta y no se inventa una dirección.

## FIFO

`src/ifx_fifo.h` es clean-room, deducido de las llamadas GPL. `ltq-osal` no
trae `ifx_fifo.h` y `lib_ifxos` no se abrió. Lleva un prefijo `u32` interno
alineado a 4; el `len` que ven los callers es el del payload. Sin lock extra:
el ioctl hace peek, `copy_to_user` y después read.

## Warnings de GCC 14 que se apagan

Son del código 4.5.0, no del port. Con `-Werror` frenaban el build:

- `-Wno-enum-conversion`: se guarda `optic_quality` en campos
  `optic_tableval_quality`, y se pasa `true`/`false` donde la función pide
  `enum optic_activation` (enable/disable de PLL RX/TX). No se tocaron esos
  call sites.
- `-Wno-missing-prototypes` y `-Wno-missing-declarations`: funciones globales
  definidas sin prototipo previo en esa TU. Los callers que las usan ya tienen
  declaración (si no, `-Werror=implicit-function-declaration` habría fallado).
- `-Wno-unused-result` solo en `drv_optic_linux.o`: los `copy_from_user` /
  `copy_to_user` del ioctl se ignoran igual que en 4.5.0. Revisar el valor de
  retorno cambiaría el ABI de error.
- `-Wno-date-time`: ver arriba.

## PORT-TODO (antes de cargar el módulo)

No hacer `insmod`. G8 cerró los ítems 1, 3, 4 y 7 de esta lista, y el 6 a
medias. Lo que sigue abierto para el primer `insmod` está en la sección G8.

1. **IRQ PMA.** Cerrado en G8: el probe guarda el virq de
   `platform_get_irq_byname` (`pma_200`, `pma_rx`, `pma_tx`). `request_irq`
   sigue en `optic_irq_set`, no en el probe.
2. **`IRQ_LEVEL`.** Quedó en 0 a propósito. Confirmar contra el ICU que no hay
   que pedir `IRQF_TRIGGER_HIGH` / `LOW`. Forzar level sin el valor viejo podía
   dejar la línea mal configurada.
3. **GPIO de signal-detect.** Cerrado el `gpio_request(bank*100+pin)`. No hay
   `signal-detect-gpios` en el DT. `optic_ll_gpio_init` deja el irq en 0 y
   devuelve `OPTIC_STATUS_INIT_FAIL`. No enciende TX. Sigue pendiente: esa
   línea no existe en el stick.
4. **SYS1.** Cerrado en G8: el `reg` "sys1" del nodo optic, no un `of_iomap`
   silencioso de `lantiq,sys1-falcon`.
5. **SYS GPE con máscara distinta de 0.** No hay llamada hoy. Sigue deshabilitado.
6. **`major_number` es `unsigned char`.** G8 rechaza el retorno negativo de
   `register_chrdev` antes de guardarlo. Un major mayor que 255 se sigue
   truncando. Preexistente.
7. **`optic_probe` / `release_mem_region`.** Cerrado en G8: esa función ya no
   está. El mapeo no reserva la región.

## Láser (predrv2)

El predriver (bit ENPD, bit 15 de FCSI TXBOSA DDC1 y de BDC1) se prende donde
lo prende el `mod_optic` de fábrica 7.5.1. Con los dos bits puestos hay luz en
la fibra. Este slice no toca `drv_onu_ploam.c`. La rama `predrv` quedó
descartada: ataba el enable a un flanco de la FSM PLOAM.

El clock del DCDC APD no se movió: se pide y se suelta en los mismos puntos.
Si el mapeo de SYS1 falla, no se escribe el enable. Límites y defaults de
bias/mod tampoco.

`tables` y `goi_init` siguen en 0 por defecto (`gpon_optic.config`).
`config_apply` exige ambos en 1: enviar las tablas arranca el worker, que
puede llegar a RUN y prender ENPD sin OLT ni ranging. No se envía un ioctl
`goi_init` explícito. La configuración sola y `optic_bosa_init` no lo prenden.

El worker también inicia GOI automáticamente al recibir `OPTIC_STATE_TABLE_CALC`
(`drv_optic_common.c:1739-1741`), tras completar las tablas. La fábrica hace
la misma llamada para el estado 4 (`00011c68_optic_thread_worker.c`) y su
`goi_init_ctrl` pasa a CALIBRATE y arma el timer (`00018388_goi_init_ctrl.c`).
La transición CALIBRATE→RUN puede entonces prender ENPD sin OLT en ambos
drivers (`00011880_optic_state_set.c`). No hay una diferencia que corregir en
este camino; el ioctl `goi_init` explícito no se envía. Un fallo de ioctl tras
enviar parte de las tablas deja el estado óptico indeterminado.

No verificado en hardware.

### Encendido y apagado

Estados, iguales en los dos árboles: CALIBRATE = 8, RUN = 9, RESET = 6,
MEASURE = 10 (`include/drv_optic_event_interface.h`). El `case 9` de fábrica
es CALIBRATE→RUN.

| Punto | Fábrica 7.5.1 | GPL 4.5.0 en este árbol |
| --- | --- | --- |
| Probe | No prende. | `optic_platform_probe` no llama `optic_tx_enable`, `goi_init` ni `optic_ll_dcdc_apd_init`. |
| Init FCSI, modo BOSA A2x | La tabla no escribe ENPD. | `fcsi_init_bosa_a21` escribe DDC1/BDC1 = `0x207F` (`drv_optic_ll_fcsi.c:314-316`, reset en `drv_optic_ll_fcsi.h:180`). Los stores con ENPD siguen comentados (`:324-329`). |
| `optic_bosa_init` | `0001f754`: `predriver_set` al entrar (línea 27). Termina en `optic_ll_int_all_set(1)` (línea 111). No hay `predriver_switch`. | `drv_optic_bosa.c:753-759`: se sacó el `predriver_switch(ENABLE)` del final (GPONSW-1035). El `optic_ll_int_all_set` de abajo queda. |
| `predriver_set` | `00024228:20-37` y `:48-50`. Restaura los dos ENPD solo si DDC1 y BDC1 ya los tenían. Si no, las máscaras `0xffff0fe0` y `0xffff83e0` no tocan el bit 15. | `drv_optic_ll_fcsi.c:739-795`. Igual. Un ENPD de un solo lado se conserva. Después del reset `0x207F` esta función no prende el láser. |
| `bosa_tx_enable` | `0001f744:23` `predriver_switch(1)`, después de alarm reset, rogue e `int_all_set`. Si el pin tx_disable (`ctrl+0x779`) está configurado y `optic_gpio_get()==1`, vuelve `-0xfb8` (`:14-15`) y no prende. Lee `p_ctrl` del device en `+0x1460` (`:9`); no chequea NULL. | `drv_optic_bosa.c:341` sigue en `predriver_switch(ENABLE)`. No se portaron el rechazo por GPIO ni `optic_alarm_state_reset`: no existe el ioctl de pin de 7.5.1 (`00022ec8`), el byte de fábrica queda `0xFF` y el enable de fábrica es incondicional. `p_dev` NULL usa `&optic_ctrl[0]` (`:322`). |
| `bosa_tx_disable` | `0001f4fc:16-18`. Limpia el bit 15 de los dos registros. Ignora el device. | `drv_optic_bosa.c:356` `predriver_switch(DISABLE)`. |
| `optic_tx_enable` | `0001e5b0:4-7`. Si el modo (`optic_ctrl+1532`) no es OMU, `bosa_tx_enable(optic_ctrl+16)`. Ese puntero es `p_dev_head` y puede ser NULL. | `drv_optic_goi.c:991-1014`. Mismo global. El NULL lo absorbe `bosa_tx_enable`. Desde el ONU solo lo llama el borde O7; ese archivo no se tocó. El ranging de fábrica usa `gtc_tx_control`, no esta función. |
| `optic_state_set(RUN)` | `00011880:79-83`. Solo si `current_state==8` y (el pin tx_disable es `0xFF` o el GPIO lee 0) llama `predriver_switch(1)`. MEASURE→RUN no entra. El reintento `bias/mod==0` (`:84-101`) llama `goi_init` hasta 3 veces después de prender. | `drv_optic_common.c:2012-2036`. Mismo borde CALIBRATE→RUN, solo `OPTIC_BOSA` y `OPTIC_BOSA_2`. OMU se saltea: su tabla FCSI deja el predriver en cero, y `predriver_switch` avisa que habilitar ENPD ahí daña el hardware. Si el switch falla se loguea y el estado igual pasa a RUN (fábrica ignora el retorno). El reintento no se portó: el `goi_init` anidado reescribe FCSI sin ENPD y el caller ya no vuelve a prenderlo. |

Quién pide RUN desde CALIBRATE: fábrica `00019a18:153-163` (estado 8, modo de medida 2, después de 6 `optic_mm_calibrate`). GPL `drv_optic_mm.c:989`, con `OPTIC_MM_MEASUREMENT_LOOP` activo (`drv_optic_common.h:147`). `goi_init` deja CALIBRATE y arranca el timer (`drv_optic_goi.c:974-977`); en este build no llama RUN. El otro `optic_state_set(RUN)` (`drv_optic_mm.c:922`) sale de MEASURE y no prende ENPD.

Un segundo `goi_init`, o un `optic_mode_set` que pasa por `optic_ctrl_reset`, reescribe la tabla A21 y apaga ENPD. Lo vuelve a prender el CALIBRATE→RUN de después. No hace falta un flanco de PLOAM.

### Qué no se portó

- `fcsi_init_bosa_2_a21` (`drv_optic_ll_fcsi.c:369-372`) sigue escribiendo ENPD en el init FCSI. El stick usa `OPTIC_BOSA`. Fuera de este slice.
- No hay `optic_event_tx_disable` (`00011690`). Si TX_DISABLE se suelta después, nadie vuelve a prender por ese flanco. El GPIO del DT es entrada y este camino no lo lee.
- `optic_powerlevel_set`: fábrica (`0001feb0`) chequea `p_dev_head` NULL. GPL usa `optic_ctrl[0]` directo. Fuera de este slice.


Upstream: gitea.osmocom.org/gpon/gpon_optic_drv @ c5b5a53ac13cfe438e7d119ef1ba6f6bee4d333a (4.5.0)
Revisión Claude: único cambio en drv_optic_calc.c = break antes de default en optic_calc_fixsetting_need; equivalente (tras el switch hay return false).

## Incidente clean-room (auditoría Claude, 2026-10-08)
En la sesión de Grok de este port, un `grep` recursivo sobre `../oss` devolvió 37 líneas de
`lib_ifxos/src/common/ifx_fifo.c` (sin licencia): firmas de `IFX_Var_Fifo_*` y 2–3 líneas de cuerpo.
Medida: se **descartó** el `ifx_fifo.h` que Grok escribió en este paquete y ambos drivers usan ahora el de
`ltq-osal/include/ifx_fifo.h` (escrito por Codex, auditado limpio). El resto de lo que vio ese grep fue
`lib_dti/dti_osmap.h` (dual BSD/GPL, permitido). Los paquetes sin licencia se movieron fuera del árbol
(`~/Software/lantiq-sdk-SIN-LICENCIA/`) para que no vuelva a pasar.

## Slice G8 — platform_driver y el contrato DT

`module_init` / `module_exit` solo registran y desregistran el
`platform_driver`. El compatible es `lantiq,falcon-gpon-optic`. `optic_init` y
`optic_exit` siguen siendo los símbolos del header público (no son `static`).
Probe y remove no llevan `__init` ni `__exit`.

Compilación: `make package/feeds/falcongpon/gpon-optic-drv/{clean,compile}
-j20 V=s` desde `../openwrt-25.12`. Exit 0, 0 errores, 0 warnings
(`CONFIG_WERROR=y`). En esta fase aún no se había cargado el módulo.

### Qué se movió a probe

`optic_platform_probe` es el cuerpo de `optic_init` de 4.5.0, en el mismo
orden, más el DT. No llama a `optic_tx_enable`, `goi_init` ni
`optic_ll_dcdc_apd_init`.

1. Chequeo de las tablas de ioctl.
2. `register_chrdev`. Si el major es negativo se aborta. Antes se guardaba en
   `unsigned char` y `if (!major_number)` no veía el error.
3. Clase `gpon-optic` y `device_create` de `optic%d`. Si un device falla se
   destruyen los anteriores.
4. `memset` de `optic_ctrl`.
5. Procfs. Si `optic_proc_install` falla, el probe sale con `-ENOMEM`. 4.5.0
   ignoraba ese retorno.
6. `timer_setup`.
7. `optic_context_init`. Si falla, se sigue, igual que 4.5.0. Esa instancia
   no queda marcada y `remove` no le llama `optic_context_free` (un free a
   medias toca fifo y thread sin inicializar).
8. Registros, virqs y GPIOs del nodo.
9. CLI y notifiers de die y de reboot. El event logger sigue apagado
   (`EVENT_LOGGER_DEBUG` no está definido); el `#ifdef` quedó en el mismo
   lugar.
10. `optic_probe_status = 1`.

`remove` deja los punteros de registro válidos hasta después de
`optic_context_free`. Ese free puede escribir las máscaras de IRQ si el
camino de TX llegó a habilitarse; el probe no lo hace. Orden: status a 0,
unregister de reboot y die, CLI, `optic_context_free` solo de los contextos
cuyo init terminó, timers, proc, devices, clase, chrdev, y recién ahí se
anulan GPIO y registros. `devm` desmapea al soltar el device.

`optic_hw_is_probed()` está exportado para `mod_onu`. Devuelve 0 si este
probe terminó, el errno si falló en serio, y `-EPROBE_DEFER` si todavía no.
Un `-EPROBE_DEFER` propio no se guarda como fallo permanente, para que el
reintento no quede envenenado.

### Nombre DT → uso

`fdtget` sobre
`../openwrt-25.12/build_dir/target-mips_24kc_musl/linux-lantiq_falcon/image-falcon_lantiq_falcon-sfp.dtb`,
nodo `/gpon-optic@1d420000`. El binario es `/usr/bin/fdtget`
(`staging_dir/host/bin/fdtget` no está instalado). Cada nombre que pide el
driver está en el DTB.

Los registros se mapean con `platform_get_resource_byname` + `devm_ioremap`.
No se reserva la región: `octrlg`, `gtc`, `status` y `sys1` también los pide
el nodo ONU, y `sys1` ya lo tiene el clock-controller del kernel.
`devm_ioremap_resource` daría `EBUSY`. En este MIPS, `ioremap` de la ventana
baja de 512 MB devuelve CKSEG1, el mismo valor que `KSEG1 | phys`. No se
cambiaron offsets ni el `| KSEG1` de `optic_register_read` / `write`.
`octrlg`, `status` y `gtc` en 4.5.0 eran el cast directo a la constante
(el `optic_probe` de esos tres estaba comentado); ahora también pasan por
`ioremap`, con la misma dirección. El orden de asignación es el de 4.5.0.

| reg-names | uso |
| --- | --- |
| `pma` | `pma` |
| `dcdc_core` | `dcdc_core` |
| `dcdc_ddr` | `dcdc_ddr` |
| `dcdc_apd` | `dcdc_apd` |
| `fcsic` | `fcsic` |
| `gtc_pma` | `gtc_pma` |
| `pma_int200` | `pma_int200` |
| `pma_intrx` | `pma_intrx` |
| `pma_inttx` | `pma_inttx` |
| `octrlg` | `octrlg` (compartido con ONU) |
| `status` | `status` (compartido con ONU) |
| `sys1` | `sys1` y `optic_sys1_dt` (compartido con ONU y con el clock del kernel) |
| `sys_gpon` | `sys_gpon` |
| `gtc` | `gtc` (compartido con ONU) |

| interrupt-names | celda en el DTB | uso |
| --- | --- | --- |
| `pma_tx` | 56 | virq en `optic_irq_tbl_bosa`; `optic_virq("pma_tx")` lo usa `drv_optic_ll_mpd.c` |
| `pma_rx` | 57 | virq en la misma tabla |
| `pma_200` | 55 | virq en la misma tabla |

`request_irq` no está en el probe. Sigue en `optic_irq_set`, cuando se activa
OMU o BOSA, y pide el virq guardado. Los hwirq 47/48/49 se eliminaron.

| propiedad | fdtget | uso |
| --- | --- | --- |
| `tx-disable-gpios` | phandle 13 (`gpio0`), pin 1, flags 0 (`GPIO_ACTIVE_HIGH`) | `devm_gpiod_get(..., "tx-disable", GPIOD_IN)`. Entrada. La maneja el host. No se llama `gpiod_direction_output`: activo en alto y salida en bajo encendería el láser. |
| `tx-fault-gpios` | gpio0 pin 2, flags 0 | `devm_gpiod_get(..., "tx-fault", GPIOD_OUT_LOW)`. Idle de fábrica, no es el enable del láser. |
| `los-gpios` | gpio0 pin 3, flags 0 | `devm_gpiod_get(..., "los", GPIOD_OUT_LOW)`. Igual que tx-fault. |

No hay `signal-detect-gpios`. `gpio-falcon` no implementa `.get_direction`,
así que `gpiod_get_direction()` devuelve `-ENOTSUPP` y el probe no lo usa
para aceptarse. La dirección queda la que pide `devm_gpiod_get`.

### Láser en este slice

Lo de abajo es el cierre de G8. La secuencia vigente del predriver está en
«Láser (predrv2)».

El probe no habilita TX. El clock del DCDC APD se pide en el mismo punto de
`optic_ll_dcdc_apd_init`, con la misma secuencia, y solo si "sys1" está
mapeado. Si no lo está, se vuelve `INIT_FAIL` antes de escribir.

### PORT-TODO para el primer insmod

No hacer `insmod` en esta slice.

1. **Signal-detect.** No hay línea en el DT. `optic_ll_gpio_init` (lo llama
   `omu_init`, no el probe) guarda irq 0 y devuelve `OPTIC_STATUS_INIT_FAIL`.
   Con `signal_detect_avail == false`, `optic_ll_int_omu_get` reporta LOS+LOL
   y no enciende TX. `signal_detect_irq` sigue siendo `uint8_t`; un virq
   mayor que 255 no entra. No se agrandó el ABI del ioctl.
2. **tx-disable.** Se reclama y no se maneja. Confirmar en el stick que quedó
   como entrada: este GPIO no se puede releer (`-ENOTSUPP`).
3. **tx-fault y los.** `GPIOD_OUT_LOW` es el idle, no un enable. Confirmar
   que el host los ve en bajo y que el láser sigue apagado.
4. **`/proc/iomem`.** Los bloques compartidos no se reservan, así que no
   figuran como región exclusiva de este driver.
5. **`context_init` a medias.** Se sigue adelante, igual que 4.5.0, y esa
   instancia no se libera. Liberarla no es seguro.
6. **`major_number`.** Sigue siendo `unsigned char`. El error negativo ya no
   pasa; un major > 255 se trunca.
7. **`IRQ_LEVEL` sigue en 0** (`IRQF_TRIGGER_NONE`). Confirmar contra el ICU
   antes de que `optic_irq_set` pida las líneas.
8. **SYS GPE con máscara distinta de 0.** Sigue en `#if 0` y `WARN_ONCE`.
   No hay llamada hoy. No se inventa una dirección.

## Correcciones R3a (F3a)

- `optic_platform_remove` apaga TX primero (`optic_tx_force_off` =
  `optic_tx_enable(false)`, el mismo camino de 4.5.0: BOSA pre-driver off /
  OMU TX PLL en reset), luego `timer_shutdown_sync` de los timers, y recién
  después libera IRQs, hilos y mapas. El reboot notifier y el die notifier
  (solo NMI) también apagan TX. Solo corren con probe exitoso.
- `optic_irq_set` devuelve int: si falla `request_irq` de `pma_tx` o `pma_rx`
  libera lo pedido y devuelve -1; `goi_init` devuelve `OPTIC_STATUS_INIT_FAIL`.
  Los demás IRQ siguen siendo best-effort. PENDIENTE: tras ese fallo el
  estado de la instancia ya quedó en RUN y el timer de medición armado
  (init ya había avanzado); el TX no se habilita solo, pero un ioctl
  de TX enable seguiría posible. Tratarlo como init fallido en omcid/script.
- `optic_enable_irq/optic_disable_irq(0)` no hacen nada; la tabla de virqs se
  pone en 0 en `optic_regs_clear`.
- `drv_optic_bosa.c` (dac_lock): si el mutex no se toma devuelve
  `OPTIC_STATUS_ERR` en vez del `ret` previo (OK). Además `IFXOS_MutexGet` ya
  no es interrumpible.
- Timers: `timer_delete_sync` en el camino de error del probe.
  PENDIENTE: `optic_timer_stop` (drv_optic_linux.c) sigue con `del_timer`
  porque puede llamarse desde el propio handler/contexto atómico.
- PENDIENTE (R3a G8-2): sin DT el insmod no loguea nada; G8-4 confirmar modo
  OMU/BOSA del stick en hardware (confirmado después: BOSA).

## Stick 2 (30-10)

`mod_optic` cargó en HW y seleccionó BOSA. Se corrigió la selección inicial del modo óptico; el siguiente ciclo de imagen debe confirmar el arranque con esa corrección. El enlace GPON con la OLT aún no se probó.
