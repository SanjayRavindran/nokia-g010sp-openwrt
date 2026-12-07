# gpon-onu-drv 4.5.0 → OpenWrt 25.12 / kernel 6.12

Tres kmods. Autoload desde G15 (ver "Slice G15" al final): `30-gpon-optic`, `31-gpon-onu`, `32-gpon-onu-netdev`.

| Paquete | Módulo | depends (modinfo) |
| --- | --- | --- |
| `kmod-gpon-onu` | `mod_onu.ko` | `mod_optic` |
| `kmod-gpon-onu-netdev` | `mod_onu_netdev.ko` | `mod_onu` |
| `kmod-gpon-onu-led-trigger` | `mod_onu_led_trigger.ko` | `mod_onu` |

Compilación verificada con `CONFIG_WERROR=y` (GCC 14.3.0): 0 errores y 0 warnings.
ELF32 MIPS big-endian, MIPS32 rel2, `vermagic=6.12.112 mod_unload MIPS32_R2 32BIT`.
Licencias de `.modinfo`: `mod_onu` `Dual BSD/GPL`, `mod_onu_netdev` `GPL v2`,
`mod_onu_led_trigger` `GPL` (las de los fuentes 4.5.0). El `.ko` del `build_dir`
lleva debug (`-g`); OpenWrt lo strippea al empaquetar.

Chip de compilación: Falcon A2x (`CONFIG_WITH_FALCON_A2X`). Microcódigo a usar
en runtime: SDK 4.48.1.0 `a2x/` (no se embebe en este paquete).

## Auditoría clean-room (Claude)

`ifx_fifo.h` (IFX_Var_Fifo_*) lo incluye `src/drv_onu_api.h:35` y vivía en lib_ifxos (sin licencia). Revisado el log
de Codex (`re/out/codex/2A.log`): la única interacción con `lib_ifxos` fue un `find` que listó la ruta
(`log:1815`); ningún comando leyó su contenido y las búsquedas excluyeron `tarballs/`. La implementación nueva en
`src/src/ifx_fifo.h` se escribió desde el uso en el driver GPL. → Mover a `ltq-osal` en la revisión.
Upstream: gitea.osmocom.org/gpon/gpon_onu_drv @ 39c6102ba1bf22b88064a83b07ba488b58de570d (4.5.0)

El `#include "ifx_fifo.h"` quedó en `src/src/drv_onu_api.h` línea 37 después de
agregar `<linux/sched.h>`. Sigue siendo el header clean-room de Codex. No se
abrió `lib_ifxos`, ni `gpon_omci_*`, `gpon_ocal*`, `gpon_flow_api*`, ni
`el_log_macros.h`.

## Cómo compilar

Requiere `ltq-osal` en staging y `kmod-gpon-optic` ya compilado. OpenWrt mueve
`Module.symvers` de optic a
`build_dir/target-mips_24kc_musl/linux-lantiq_falcon/symvers/gpon-optic-drv.symvers`
y `KERNEL_MAKE` lo pasa solo en `KBUILD_EXTRA_SYMBOLS`. Este Kbuild no lo
pisa. `DEPENDS:=+kmod-gpon-optic` hace que optic se construya antes.
`modinfo` de `mod_onu.ko` queda con `depends=mod_optic` (símbolos
`optic_tx_enable`, `optic_powerlevel_set`, `optic_ll_tx_fifo_set`,
`optic_ll_tx_fifo_get`, `optic_ll_tx_laserdelay_set`, `goi_lts_trigger`).

Desde el árbol OpenWrt (`feeds.conf.default` ya tiene `src-link falcongpon`):

```sh
make package/gpon-onu-drv/compile V=s -j20
```

Desde este feed:

```sh
make -C gpon-onu-drv TOPDIR="$(realpath ../openwrt-25.12)" compile V=s -j20
```

Salida: `../openwrt-25.12/build_dir/target-mips_24kc_musl/gpon-onu-drv-4.5.0/mod_onu.ko`
(y `mod_onu_netdev.ko`, `mod_onu_led_trigger.ko`).

`Build/InstallDev` copia `src/include/*.h` a `usr/include/onu_drv` (ABI ioctl
4.5.0). Eso corre cuando otro paquete depende de este, no en el `compile` pelado.

Defines de Kbuild: `LINUX`, `CONFIG_WITH_FALCON_A2X`, `HAVE_CONFIG_H`.
`__KERNEL__` y `MODULE` los pone el kbuild. `src/src/drv_onu_config.h` reemplaza
el header de autoconf: CLI, CLI dump, procfs, debug, COP debug y SCE debug sí;
dispositivo `ONU_DEVICE_PSB98030`; `ONU_MAX_ETH_UNI 4`. No: event logger,
remote ONU, remote-only, `ONU_LIBRARY`, `ONU_SIMULATION`, TOD por ASC1,
export de símbolos de debug. No se construyen `onu` / `gtop` / `gexdump`.

`build-test/` era una copia a medias del árbol (mismos fuentes, objetos de un
compile interrumpido). Se borró. El port vive en `src/`, `Kbuild` y `Makefile`.

## API de kernel

`drv_onu_linux.c`:

- `init_timer` + índice → `timer_setup(..., 0)`. El índice sale de
  `timer - onu_timer` (`ONU_MAX_TIMER` es 8, así que la mitad alta queda 0).
- proc: `struct file_operations` → `struct proc_ops`
  (`proc_open` / `proc_read` / `proc_lseek` / `proc_release`, sin `.owner`) y
  `PDE()->data` → `pde_data`.
- `class_create(THIS_MODULE, "gpondev")` → `class_create("gpondev")`.
- `ioremap_nocache` → `ioremap`.
- `asm/uaccess.h` → `linux/uaccess.h`. No hay `set_fs`.
- `DEFINE_SEMAPHORE(RW_buf_sem)` → `DEFINE_SEMAPHORE(RW_buf_sem, 1)`. En 4.5.0
  el semáforo no se usa; quedó `__maybe_unused`.
- `time_to_tm` → `time64_to_tm`.
- `MODULE_SUPPORTED_DEVICE()` se eliminó. No tenía efecto en runtime.
- `IRQ_LEVEL` no es flag de `request_irq` en 6.12. El flag quedó en 0
  (`IRQF_TRIGGER_NONE`): no fuerza el tipo de disparo del ICU.
- `__DATE__` / `__TIME__` del proc `version` se conservan. Kbuild pasa
  `-Wno-date-time`.
- `copy_*_user` sigue ignorando el valor de retorno, como en 4.5.0
  (`-Wno-unused-result` solo en `drv_onu_linux.o`).
- `memcpy(&info->ver.major, ..., 4)` escribía 4 bytes sobre un `uint8_t`.
  Fortify de 6.12 lo rechaza. Ahora copia `sizeof(struct pe_fw_ver)` (4)
  sobre `&info->ver`. Mismos bytes, mismo sitio.
- `register_chrdev` sigue guardándose en `unsigned char major_number`. Es el
  bug previo de 4.5.0 (un major > 255 se trunca). No se tocó.

`drv_onu_api.h` incluye `<linux/sched.h>` antes de IFXOS. `ifxos_event.h`
expande `wait_event_interruptible_timeout` y `linux/wait.h` de 6.12 no trae
`MAX_SCHEDULE_TIMEOUT`. No se modificó `ltq-osal`.

IRQ: 6.12 ya no publica `FALCON_IRQ_*`. Se definen en `drv_onu_linux.c` con
los números del BSP viejo, después del include de plataforma (un header
sombra perdería contra `-I arch/.../falcon`):

| Nombre | Expresión | hwirq |
| --- | --- | --- |
| TOD | `INT_NUM_IM1_IRL0 + 14` | 54 |
| IQM | `INT_NUM_IM2_IRL0 + 10` | 82 |
| TMU | `INT_NUM_IM2_IRL0 + 12` | 84 |
| LINK1 | `INT_NUM_IM2_IRL0 + 14` | 86 |
| CONFIG_BREAK | `INT_NUM_IM2_IRL0 + 19` | 91 |
| GTC_DS | `INT_NUM_IM2_IRL0 + 29` | 101 |
| GTC_US | `INT_NUM_IM2_IRL0 + 30` | 102 |

El ICU de Falcon es un dominio lineal. Esos números son hwirq, no virq.
`request_irq` no se apagó.

`drv_onu_ll_sys.c`: activate / deactivate / clk_enable / clk_disable /
activate_or_reboot repiten el orden de `sysctl_*` en
`arch/mips/lantiq/falcon/sysctrl.c`, sobre los punteros que ya mapea el
driver (`SYS1` `KSEG1|0x1EF00000`, `SYS_ETH` `KSEG1|0x1DB00000`, `SYS_GPE`
`KSEG1|0x1D700000`). Acceso `reg_w32` → `__raw_writel` (big-endian; un
`writel` swapearía el bit de clock). Si el bloque no está mapeado, las
acciones no escriben. `activate_or_reboot` lee `ACT` (0x24), no `ACTS`.
La espera es 1e6 lecturas; si vence, `printk` y sigue. El `do { (void)0; }`
está solo para que `-Wempty-body` no corte la espera.

`sys_eth_hw_is_activated` se dejó como en 4.5.0: mira `sys_eth` CLKS y
después `sys_gpe` ACTS con la misma máscara, y no comprueba NULL. No es el
`is_activated` de sysctrl.

`drv_onu_ll_gtc.c`: el parámetro `delimiter` pasó de `const uint8_t *` a
`const uint8_t[3]`, igual que el prototipo. GCC 14 rechaza el desajuste
(`-Warray-parameter`).

`drv_onu_gpe.c`: `onu_gpe_omci_handle` devuelve `enum onu_errorcode`, como
el prototipo. Sigue retornando `ONU_STATUS_OK`.

`drv_onu_gpe_tables.c`: `<asm/unaligned.h>` → `<linux/unaligned.h>`.
`union gpe_mc_addr` mide 6 bytes (MAC) y el camino IPv4 solo copia 4.
Esos 2 bytes de cola quedaban sin inicializar y el callee inline los veía.
Ahora la unión arranca en cero y después se copia `in->ip`. La clave IPv4
(4 bytes) no cambia; la cola ya no es basura de stack.

`drv_onu_cli_core.c`: `strict_strtoll` no existe. `kstrtoll` ocupa su lugar.
Igual que antes, no escribe `*endp`. Si la conversión falla, devuelve 0 en
vez de un `long long` sin inicializar.

`drv_onu_ll_fsqm.c` y `drv_onu_ll_tmu.c`: `seq_printf` es `void`. El reintento
del iterator cuando no entra en el buffer usa `seq_has_overflowed`.

`drv_onu_lan.c` y `drv_onu_ploam.c`: los `switch` que caían al case siguiente
a propósito llevan `fallthrough;`. En PLOAM, O0/O1 siguen poniendo
`sstart_min = 0xFFFF` y después hacen el cleanup de O2. `optic_tx_enable`
de O7 y de la salida de O7 no se movió.

`drv_onu_lan.c`: `ctrl->lan_port_en_fct != NULL` comparaba el array (siempre
verdadero). El resto del archivo compara el puntero del puerto. Ahora esta
llamada también: `ctrl->lan_port_en_fct[param->index] != NULL`. Si el handler
no está registrado, no se llama (antes habría sido un salto a NULL).

`drv_onu_notifier.c`: se sacó `<linux/sysdev.h>`. `name` es
`char[IFNAMSIZ]`, así que `name == NULL` era siempre falso y GCC 14 lo
rechaza. El `NULL` del argumento `const char *` se conserva.
`<linux/if.h>` está en el header por `IFNAMSIZ`.

`netdev/drv_onu_netdev.c`:

- `.remove` de `platform_driver` es `void`.
- `ndo_set_multicast_list` → `ndo_set_rx_mode` (misma función).
- `ndo_do_ioctl` → `ndo_eth_ioctl`. La función sigue devolviendo
  `-EOPNOTSUPP` para todo cmd. No se usa `ndo_siocdevprivate` (tiene un
  argumento de más).
- `ndo_tx_timeout` gana `unsigned int txqueue`, sin usarlo.
- `ndo_start_xmit` devuelve `netdev_tx_t` / `NETDEV_TX_OK` (sigue siendo 0).
- Se borró `dev->last_rx` (el campo no existe; era el timestamp de bonding).
- `dev->trans_start = jiffies` → `netif_trans_update(dev)` (cola 0).
- `memcpy` sobre `dev->dev_addr` → `eth_hw_addr_set` (`dev_addr` es const).

`led-trigger/drv_onu_led_trigger.c`:

- Se sacó `<linux/sysdev.h>` y la `led_set_brightness` local, que redefinía
  el símbolo exportado. Se usa la del kernel.
- `setup_timer` → `timer_setup` + `from_timer`. Si `onu_dev` es NULL el
  timer sigue saliendo sin reprogramarse.
- `activate` del trigger devuelve `int`: 0, o `-ENOMEM` / el error de
  `device_create_file`.

Kbuild también apaga, por código 4.5.0 y no por el port:
`-Wno-enum-conversion`, `-Wno-missing-prototypes`,
`-Wno-missing-declarations`, `-Wno-cast-function-type` (la tabla de ioctl
castea handlers a `onu_function1_t` / `onu_function2_t`).
`CONFIG_FRAME_WARN` es 1024. Se sube el techo, sin mover los structs a heap:
`drv_onu_cli.o` 2048 (mensaje OMCI de 1980), `drv_onu_cli_misc.o` 3072
(contador TR-181, frame 2104), `drv_onu_gpe.o` 2048 (frame 1040).

## Láser

No se cambiaron límites, defaults ni el orden de `optic_tx_enable`. Ante la
duda el TX sigue deshabilitado por el mismo camino de 4.5.0 (salida a O7
apaga, salir de O7 enciende).

## PORT-TODO

- No hacer `insmod`. Las IRQ hwirq del BSP viejo las reemplazó G8 (sección de
  abajo): el probe guarda el virq de `platform_get_irq_byname`. `request_irq`
  sigue en `onu_irq_mask_set`, no en el probe.
- `sys_eth_hw_is_activated` sigue leyendo `sys_gpe` ACTS y no tolera un
  puntero sin mapear. No "corregir" el registro sin una medida en el stick.
- `unsigned char major_number` trunca el major. Preexistente.
- `ifx_fifo.h` debería mudarse a `ltq-osal` en la revisión, no quedarse en
  el driver.
- Los frames grandes de CLI/GPE siguen en el stack (8 KB de pila de kernel
  en este MIPS). El techo de warning se subió; no se pasó a `kmalloc`.
- `onu_strtoll` no avanza `endp`. Un array de `long long` en la CLI parsea
  un solo elemento, igual que con `strict_strtoll`.
- Nota histórica de esta fase: luego O1/O2 sí se probaron en el stick 2; ver G15 y el estado al final.

## Slice G8 — platform_driver y el contrato DT

`module_init` / `module_exit` solo registran y desregistran el
`platform_driver`. El compatible es `lantiq,falcon-gpon-onu`. `onu_init` y
`onu_exit` siguen siendo los símbolos del header (no son `static`). Probe y
remove no llevan `__init` ni `__exit`.

Compilación, después de optic:
`make package/feeds/falcongpon/gpon-onu-drv/{clean,compile} -j20 V=s` desde
`../openwrt-25.12`. Exit 0, 0 errores, 0 warnings (`CONFIG_WERROR=y`).
`optic_hw_is_probed` quedó en `symvers/gpon-optic-drv.symvers`
(`EXPORT_SYMBOL`). En esta fase aún no se había cargado el módulo. `mod_onu_netdev` y
`mod_onu_led_trigger` se siguen construyendo con este paquete; no consumen
el DT.

### Qué se movió a probe

Lo primero que hace `onu_platform_probe` es `optic_hw_is_probed()`. Si optic
no terminó, devuelve `-EPROBE_DEFER` y no toca chrdev ni registros. Si el
probe de optic falló en serio, propaga ese errno y no reintenta para siempre.
La dependencia de símbolos exportados (`optic_tx_enable` y el resto) no
cambió.

Después corre el cuerpo de `onu_init` de 4.5.0:

1. Nivel de debug y chequeo de las tablas de ioctl.
2. `register_chrdev`. El major negativo aborta; antes se perdía en el
   `unsigned char`.
3. Clase `gpondev` y `device_create` de `onu%d`, con unwind si uno falla.
4. `memset` de `onu_control`.
5. Mapas de registros y virqs del nodo. Si falta un nombre, se anulan los
   punteros ya tomados y se destruyen los devices.
6. Procfs (el retorno se sigue ignorando, igual que 4.5.0), timers,
   spinlocks, CLI, `onu_hot_plug_state(0, 0)` y el notifier de die.

No llama a `optic_tx_enable`. El encendido sigue siendo el de PLOAM: salir
de O7 prende, volver a O7 apaga.

`remove`, con los punteros todavía válidos hasta el final: unregister del
notifier de die, `onu_irq_mask_set(0)` (suelta los IRQ que se hayan pedido),
CLI, workers / PE / devices / PLOAM, timers, proc, devices, clase, chrdev,
y ahí `onu_regs_clear`. El índice `pe_fw[i]` dentro del loop de `num_pe` es
el de 4.5.0; no se corrigió.

### Nombre DT → uso

`fdtget` sobre el mismo
`image-falcon_lantiq_falcon-sfp.dtb`, nodo `/gpon-onu@1d400100`. Cada nombre
que pide el driver está. `config`, `fsqm` y `fsqm_err` están en el DT y no
se piden: no están en `onu_irq_tbl[]`.

Un `ioremap` por `reg-names`, puntero al inicio del bloque. Los sub-bloques
(cuatro `octrll`, cuatro `ictrll`, dos `ictrlc`, `link0+1+2`, `pe0..pe5`)
siguen siendo offsets dentro de ese puntero; no se parten. Mismo método que
optic: sin `request_mem_region`, porque `octrlg`, `gtc`, `status` y `sys1`
están compartidos. En este MIPS el puntero vale lo mismo que el `KSEG1 | phys`
de 4.5.0. `onu_register_read` / `write` siguen siendo `__raw_readl` /
`__raw_writel` sobre ese puntero.

| reg-names | puntero | nota |
| --- | --- | --- |
| `gtc` | `gtc` | compartido con optic |
| `gpearb` | `gpearb` | |
| `eim` | `eim` | |
| `sxgmii` | `sxgmii` | el PCS SGMII se toca por este bloque |
| `iqm` | `iqm` | |
| `fsqm` | `fsqm` | |
| `ictrlc` | `ictrlc` | 2 × `ONU_ICTRLC0_SIZE` |
| `octrlc` | `octrlc` | |
| `ictrll` | `ictrll` | 4 × `ONU_ICTRLL0_SIZE` |
| `ictrlg` | `ictrlg` | |
| `octrll` | `octrll` | 4 × `ONU_OCTRLL0_SIZE` |
| `octrlg` | `octrlg` | compartido con optic |
| `sys_eth` | `sys_eth` | |
| `sys_gpe` | `sys_gpe` | |
| `tmu` | `tmu` | |
| `sbs0ctrl` | `sbs0ctrl` | |
| `merge` | `merge` | |
| `disp` | `disp` | |
| `link` | `link` | link0+link1+link2 |
| `pe` | `pe` | pe0..pe5 |
| `tbm` | `tbm` | |
| `pctrl` | `pctrl` | |
| `tod` | `tod` | |
| `status` | `status` | compartido con optic |
| `sys1` | `sys1` | compartido con optic y con el clock del kernel |

| interrupt-names | celda en el DTB | nombre en `/proc` | se pide |
| --- | --- | --- | --- |
| `gtc_ds` | 101 | `gtc_ds` | sí |
| `gtc_us` | 102 | `gtc_us` | sí |
| `iqm` | 82 | `iqm` | sí |
| `tmu` | 84 | `tmu` | sí |
| `config_break` | 91 | `cfg_brk` | sí. El nombre del DT no es el de `/proc`. |
| `tod` | 54 | `tod` | sí |
| `link` | 86 | `link` | sí |
| `config` | 92 | — | no. Está en el DT, no en `onu_irq_tbl[]`. |
| `fsqm` | 83 | — | no, igual |
| `fsqm_err` | 147 | — | no, igual |

`request_irq` sigue en `onu_irq_mask_set`, no en el probe. Los defines
`FALCON_IRQ_*` (hwirq) se eliminaron.

Fuera del nodo, a propósito, siguen en KSEG1 directo:

- `ONU_SBS0RAM` `0x1f200000` / `0x130000`. El `memcpy` del firmware GPHY en
  `drv_onu_linux.c` y el packet buffer de `drv_onu_ll_ssb.c`.
- `ONU_SGMII` `0x1d808c00`. No se ioremaps. El camino del stick es `sys_eth`
  más el PCS de `sxgmii`.
- ASC1 / PADCTRL de `drv_onu_ll_tod_asc.c`. Ese camino está apagado en
  `drv_onu_config.h`. No se tocó.

### Láser en este slice

El probe no llama a `optic_tx_enable`. Si optic no está listo, onu ni
siquiera mapea: `-EPROBE_DEFER`. No hay un camino nuevo que prenda el láser
antes que PLOAM.

### PORT-TODO para el primer insmod

No hacer `insmod` en esta slice.

1. **`ONU_SBS0RAM` y `ONU_SGMII`.** Siguen en KSEG1 directo. No están en el
   nodo. No moverlos sin medir en el stick.
2. **ASC1 / PADCTRL.** Camino TOD-ASC apagado. No se portó a gpiod.
3. **`config`, `fsqm`, `fsqm_err`.** Presentes en el DT, sin `request_irq`.
   4.5.0 tampoco los pedía. No agregarlos al primer insmod.
4. **`sys_eth_hw_is_activated`.** Sigue leyendo `sys_gpe` ACTS y no tolera un
   puntero sin mapear. El probe ahora mapea `sys_gpe` antes de volver; un
   fallo de mapa aborta. No cambiar el registro sin una medida.
5. **`major_number`.** Sigue siendo `unsigned char`. El negativo ya se
   rechaza; un major > 255 se trunca.
6. **`pe_fw[i]`** dentro del loop `j < num_pe` en `remove`. Bug de 4.5.0, se
   dejó.
7. **Bloques compartidos** no salen como reserva exclusiva en `/proc/iomem`.
8. **`ifx_fifo.h`**, los frames grandes de CLI/GPE y `onu_strtoll` siguen
   como en la lista de arriba. No son de este slice.

## Correcciones R3a (F3a)

- `onu_platform_remove`: `timer_shutdown_sync` de `onu_timer[]` al inicio
  (antes de liberar `onu_control`), en lugar de `del_timer` al final.
- `IFX_Var_Fifo_peekElement` es de solo lectura (ver `ltq-osal`), con lo que
  el peek sin lock de `onu_worker_thread` ya no muta `used/tail`.
- PENDIENTE: `onu_timer_stop` (`del_timer`), `pe_fw[i]`/`pe_fw[j]` en remove
  (bug heredado, inocuo con 1 PE), `onu_irq_mask_set` marca enabled aunque
  `request_irq` falle, permisos 0600 de /dev/onu0.


## Slice G15 — LAN/SGMII hacia el host (cambios locales respecto de 4.5.0)

4.5.0 no trae soporte funcional del puerto SGMII (el `lan.sh` de 4.5.0 lo deja comentado). Lo que faltaba
para que el netdev del host pase tráfico, y lo que se agregó:

| Falta en 4.5.0 | Cambio |
| --- | --- |
| `sgmii_port_enable` solo habilitaba el reloj del PCS; el GMAC del puerto nunca se activaba | activa `SYS_ETH_ACT_SGMII`, inicializa el PCS y activa `SYS_ETH_ACT_GMAC<n>` (`drv_onu_lan.c`) |
| nadie registraba `lan_port_sts_fct` para SGMII: `lan_link_status` quedaba en 0, el netdev sin carrier y sin `net_rx_enable` | `sgmii_port_status_update` (poll de 500 ms): link = estado del PCS; al subir habilita el egreso del puerto en TMU/enqueue |
| el timer de poll de LAN y el modo paquete del firmware PE (`gpe_sce_process_mode_set`) solo arrancan en `FIO_ONU_LINE_ENABLE_SET` (FSM PLOAM) | `sgmii_port_enable(true)` los arranca una vez, sin tocar la parte PON ni el láser. `FIO_ONU_LINE_ENABLE_SET` después repite lo mismo sin daño |
| config MAC/EIM del puerto (GMII, flow control, FCS, duplex, velocidad, LPI) | igual que los otros puertos en modo MAC (`sgmii_config_set`) |
| init del PCS TBI/SGMII (en 7.5.1 es `eim_sgmii_init`, no portada) | `eim_sgmii_pcs_init` programa el PCS sxgmii. Desde o2, `eim_sgmii_serdes_init` además arranca el PMA en `0x1D808C00` (secuencia de `sgmii_init` de U-Boot, 1 Gbit/s) al habilitar el puerto. PCS en 1000BASE-X (SGMIIC en TBI, extensión de carrier). O2 verificado en stick 2 con ping y SSH |

Parámetro de `mod_onu`: `sgmii_pcs` (0: no tocar el PCS y dar el link por arriba; 1: TBI + autonegociación Clause 37
(base page 1000BASE-X, full duplex); 2: TBI sin autonegociación, link = receptor sincronizado; 3 (default): como 1 y,
si en 20 s no hay pareja de autonegociación pero el receptor está sincronizado, pasa a 2). El estado se loguea en
dmesg (`[onu] SGMII port ... link up/down (pcs mode N, tbistat 0x..)`). Cambiarlo: `/etc/modules.d/31-gpon-onu`
(`mod_onu sgmii_pcs=N`) y reiniciar.

`drv_onu_netdev.c`: parámetros `lct_uni_mask` (máscara de UNI con netdev; -1 = como 4.5.0) y `lct_renumber`
(nombrar lct0.. en orden). El SGMII es la UNI 3 en el modelo de mux de 4.5.0; con `lct_uni_mask=8 lct_renumber=1`
queda como `lct0` (el nombre que usa todo el feed). `set_mac_address` ya no falla antes del init del GPE (netifd
fija la MAC en S20, el GPE se inicializa en S62): la MAC queda en el netdev y `gpon-lan` la pasa al GPE después.
Los netdev nacen con MAC aleatoria (4.5.0 los dejaba en 00:00:00:00:00:00).

## Verificación O2 y ajustes posteriores (30-10)

En el stick 2, el PMA SGMII se rearma tras el reset de SERDES que hace `mod_onu`; el host respondió por `lct0` (ping 20/20, SSH). La entrada LCT usa excepción del UNI 3; la salida CPU usa EPN/scheduler 69 y cola `0xa8`; el egreso LAN usa EPN `64+uni` y cola `0x80+uni*8` (UNI 3: 67/`0x98`). El RX usa la longitud real de trama, actualiza el contador VUNI y libera el skb cuando no hay callback o éste lo rechaza. Falta comprobar tráfico GPON/PPPoE con la OLT.
