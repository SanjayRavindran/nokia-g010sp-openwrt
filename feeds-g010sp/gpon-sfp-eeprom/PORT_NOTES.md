## gpon-sfp-eeprom (G11a kmod + firmware, G11b daemon)

Clean-room desde `../re/out/grok/G5_sfp_i2c_spec.md`. Nada de `sfp_i2c_vpe.bin`, `mod_sfp_i2c.ko`, `sfp_i2c` ni `re/decomp` fue abierto.

### Piezas
| Archivo | Qué es |
|---|---|
| `include/sfp_eeprom.h` | ABI público (mailbox G5 §3, ioctl §7.2). Congelado: el daemon (G11b) lo usa. No se modificó en la revisión final. |
| `gpon_sfp_eeprom.c` | kmod `gpon_sfp_eeprom` (platform_driver sobre `lantiq,falcon-sfp-i2c`): `/dev/sfp_eeprom0/1`, 13 ioctl, carga del firmware, arranque de VPE1. |
| `fw/` | Firmware VPE1 propio (`start.S`, `sfp_vpe.c`, `i2c_engine.c`, `vpe.ld`) y test de host. Salida `sfp_eeprom_vpe.bin` (8192 bytes desde F3b: vectores propios alineados a 4 KiB en load+0x1000; el código ocupa ~1.7 KiB). |
| `src/daemon/`, `files/` | G11b. Se integran como subpaquete `sfp-eeprom` en el `Makefile` raíz. |
| `../openwrt-patches/0004-*.patch` | DTS + config del kernel; el layout final suma 0009/0010. |

### Cambios de API de kernel (frente al 3.10 de fábrica)
- `ltq_sysctl_activate/deactivate(0, 0x02000000)` no existe: `sys1_set()` escribe CLKEN+ACT (o CLKCLR+DEACT) en el nodo `lantiq,sys1-falcon` (`of_iomap`) y espera ACTS, igual que `sysctl_activate` de `falcon/sysctrl.c`. Máscara 0x02000000 (bit 25, MPS), sin renombrar. Los accesos son `__raw_readl`/`__raw_writel` (como `ltq_r32`/`ltq_w32`): con `CONFIG_CPU_BIG_ENDIAN` y `CONFIG_SWAP_IO_SPACE`, `readl`/`writel` invierten la palabra y la máscara cae en el bit 1, que no es un clock. En el stick 2 eso era el `-ETIMEDOUT` (-145) del probe, antes de cargar la VPE1. Si MPS no confirma, el dmesg deja `CLKS` y `ACTS`. Si `vpe1_sw_start` falla o `inst[1].tag` no llega a 1 en 100 ms, el dmesg deja el buzón (tags, addrs, `scl_to`, gpios, `proc`) y el TC de la VPE1 (`tcrestart` es el PC). Si H estaba en claro, el TC se detiene solo para esa lectura y `TCHalt` vuelve a su valor anterior antes de soltar VPC: el fallo de `vpe1_sw_start` no llama a `vpe1_sw_stop`, y dejar H puesto congela al ocupante. Un TC que ya estaba detenido no se reanuda. `tchalt` en el log es el valor de antes de esa pausa.
- `gpio_request(39/40)` -> `devm_gpiod_get("sda"/"scl")` del nodo DT; se exige `desc_to_gpio()==39/40` porque el firmware hace `pin % 32` contra el banco 1 en duro. `mod-def` se pide como salida lógica 1 (ACTIVE_LOW => pin en bajo, módulo presente).
- `fops`/`class_create` con la API 6.12 (por nombre de miembro, `class_create(name)`). `remove` es `void`.
- `vpe1_get_load_addr/get_max_mem/sw_start/sw_stop`: solo existen con `CONFIG_IFX_VPE_EXT` (depende de `MIPS_VPE_LOADER`); el kernel actual los tiene apagados. Sin ellos el probe falla con `-EOPNOTSUPP` y un `dev_err` claro (PORT-TODO resuelto por el parche 0004, que no se aplica acá). La rama con VPE se compiló aparte con `-DCONFIG_IFX_VPE_EXT -Werror` (OK).
- CP0 de VPE0 antes de `vpe1_sw_start` (G5 §7.3.11): VPEConf0 bit16=0, VPEOpt bit11=1, con `local_irq_save`+`dmt`+`dvpe`, y config state con **MVPControl.VPC (bit 1)**. La spec dice `|= 8`; el bit 3 está reservado en el 34K y el VPC arquitectónico es el bit 1 (el mismo que usa `vpe_run`). Se suelta VPC al final (`vpe_run` lo vuelve a poner). Desvío deliberado, a confirmar en hardware.
- Fixup `0xC0DAFEED`: el firmware es de dirección fija (`-G 0 -mno-abicalls`, sin PIC), así que lleva un descriptor con `count=2` (sin entradas) para que el loader haga su escaneo y la escritura de `load+gp_off` sin tocar nada.
- `poll` devuelve `EPOLLIN` si algún bit wr_seen/rd_seen está en 1, sin `poll_wait` (como el original: el daemon hace `select` con timeout). No borra los bits.
- El bounce `io_buf` (0x120) se pone a cero antes de cada ioctl (el original no); solo elimina bytes viejos si el caller manda menos de lo que el comando lee.
- En `remove`: VPE1 se detiene, SDA/SCL se dejan como entrada (un VPE detenido no puede soltar el bus), se desactiva SYS1.

### Firmware VPE1
- C freestanding + `start.S` (stack, limpieza de BSS, salto a `sfp_vpe_main`). `-march=24kc -mabi=32 -EB -msoft-float -G 0 -mno-abicalls -fno-pic -ffreestanding -nostdlib -Os`, link en 0x83f00000 (`vpe.ld`), `objcopy -O binary`. **Tamaño: 8192 bytes en el .bin** (text 5948 con el hueco de alineación del vector; el código real ~1.7 KiB; fábrica 3240). Pila 2 KiB justo después de la imagen, dentro de los 128 KiB reservados para VPE1.
- Máquina I2C (`i2c_engine.c`, la misma que se compila en x86): G5 §6 tal cual. Poll de SCL 1000 iteraciones, START ya visto por el loop principal, lectura MSB-first con detección de STOP (SDA sube con SCL alto, -3) y repeated START (SDA baja, -2), ACK, match de `byte>>1` contra `addr` de las dos instancias (addr >= 0x80 no matchea), `set_offs` + `write_next` con máscara WP (`(v & ~m) | (old & m)`) y bit wr_seen, `read_next` con rd_seen, wrap mod 256, abort suelta SCL y SDA. No responde mientras `processing_enable == 0`. Open-drain: 0 = OUTCLR+DIRSET, 1 = DIRCLR.
- Loop principal (§5): `wait`; si SDA=0, SCL=1 y flag=1: spin en `*0xbd004204`, transacción, store 0; `sync`; ack en IRNCR. Se conservan CP0 de VPE1 (VPEConf0 bit16=0, VPEOpt=0x700, Status=0x800), el store 0x20 en 0xbf880330 y el spin/clear de 0xbd004204 sin inventar un productor. `data_init` (XOR 0x80/0x7f, direcciones 0x50/0x51, DIRCLR de SCL y luego SDA) y alta del IRN/EXINTCR0 de SDA.

### Timing (cálculo, NO medido)
No hay retardo de bit: el master pone el reloj. Suposiciones: CPU 333-400 MHz, un acceso MMIO KSEG1 por el bus FPI ~40 ciclos de CPU, ~10 instrucciones por llamada indirecta.
- Una vuelta de `wait_scl` = llamada + lectura de GPIO_IN ~ 55 ciclos (0.14-0.17 us). Latencia de detección de un flanco de SCL <= 1 vuelta.
- Camino crítico de escritura de SDA tras la caída de SCL: detección (<=55) + `drive_sda` (2 stores OUTCLR/DIRSET ~ 80, o 1 store DIRCLR ~ 40) ~ 135 ciclos ~ 0.34-0.40 us.
- 100 kHz: tLOW 4.7 us (~1900 ciclos), tVD;DAT permitido 3.4 us -> margen ~8x. 400 kHz: tLOW 1.3 us, tVD;DAT 0.9 us -> margen ~2x. 1 MHz (Fm+): tVD;DAT 0.45 us, sin margen, no soportado.
- Primer bit tras START: el firmware debe llegar a `wait_scl(0)` antes de que SCL suba por primera vez (tHD;STA+tLOW = 4.0+4.7 us a 100 kHz, 0.6+1.3 us a 400 kHz). Latencia estimada wake + 3 lecturas + gate ~ 300 ciclos ~ 0.8 us: pasa a 400 kHz con ~2x. Hay que medirla con analizador lógico.
- F3b/A2: el timeout de `wait_scl` ya no es de 1000 sondeos (~150 us) sino de tiempo, con CP0 Count (mfc0 $9, sin acceso al bus). Valor en `mem->scl_to_units` (u16 en +0x486, unidades de 1024 ticks); el kmod lo llena con `mips_hpt_frequency/125` (~8 ms); 0 = default del firmware 2048 unidades (10.5 ms si Count = 200 MHz, que es CPU 400 MHz / 2: supuesto, `hw_facts.md` no documenta la frecuencia). Margen para el i2c-mv64xxx del Turris, que deja SCL en bajo hasta atender su IRQ; sigue por debajo del tTIMEOUT SMBus (25-35 ms). Máximo con SDA tomado: un ACK o un bit 0, es decir el timeout.

### Cómo compilar y probar
- Test del motor en x86: `make -C gpon-sfp-eeprom/fw test` (y `make -C gpon-sfp-eeprom/src/daemon test` para el daemon).
- Firmware a mano: `make -C gpon-sfp-eeprom/fw firmware` (busca el toolchain de `../openwrt-25.12/staging_dir`).
- Paquetes: `cd ../openwrt-25.12 && ./scripts/feeds update falcongpon && ./scripts/feeds install -p falcongpon gpon-sfp-eeprom`, luego `make package/feeds/falcongpon/gpon-sfp-eeprom/compile -j20 V=s CONFIG_PACKAGE_kmod-gpon-sfp-eeprom=y CONFIG_PACKAGE_sfp-eeprom=y`. El Makefile copia todo a `build_dir` y compila ahí; produce `kmod-gpon-sfp-eeprom` (kmod + `/lib/firmware/sfp_eeprom_vpe.bin`, AUTOLOAD) y `sfp-eeprom` (daemon, init, config).

### Parche 0004 (base histórica; layout final en 0009/0010)
DTS de placa: `reserved-memory` `vpe1@3f00000` (128 KiB, no-map; ramoops ocupa los 128 KiB siguientes) y `&i2c` en `disabled`. Config 6.12 de falcon: `CONFIG_MIPS_VPE_LOADER=y`, `CONFIG_IFX_VPE_EXT=y`. Verificado con `patch --dry-run` sobre copia de los dos archivos, y el DTS preprocesado compila con el `dtc` del kernel. El bootloader debe seguir pasando `vpe1_load_addr=0x83f00000 vpe1_mem=1M` (el `__setup` solo lee la línea de comandos).

### PORT-TODO / riesgos para el primer insmod
Ver `../re/out/claude/G11a.md`.

### F3b: bootargs requeridos (B1)
El kernel necesita en la command line **`maxvpes=1 maxtcs=1 vpe1_load_addr=0x83f00000 vpe1_mem=1M`**. Sin `maxvpes=1 maxtcs=1` el VPE loader no crea ningún VPE1 (`vpe_module_init` devuelve -ENODEV) y `vpe1_sw_start()` hacía NULL deref. Ahora: (a) parche 156 (dentro de 0004, nuevo archivo `patches-6.12/156-lantiq-VPE-null-check.patch`) hace que `vpe1_sw_start/stop` devuelvan -1 si no hay VPE1; (b) el kmod hace `dev_err` nombrando los argumentos que faltan, tanto si `vpe1_load_addr/mem` no coinciden como si `vpe1_sw_start` falla. El U-Boot de fábrica pasa solo `vpe1_load_addr/vpe1_mem` (`hw_facts.md`): hay que agregar `maxvpes=1 maxtcs=1` al bootargs del U-Boot (o ver la opción DTB en el encabezado de 0004: `chosen/bootargs` + `CONFIG_MIPS_CMDLINE_DTB_EXTEND=y`; con el `FROM_DTB` actual un bootargs en el DTS pisaría los de U-Boot; no aplicada).

### F3b: cambios (R3b)
- A1: A0[92] = 0x68 (sin "address change required"); checksums recalculados; test.
- A2: ver Timing.
- A3: el daemon concilia A2[110] bit 6 por nivel en cada vuelta y tras cada wr_seen (`sff_tx_plan/sff_tx_done`); reload no toca ningún cache del láser. DISABLE se reintenta hasta confirmar; ENABLE solo con disable confirmado y una vez por periodo con bit 6 = 0 (un enable fallido no se reintenta). Respawn del daemon tras un DISABLE: queda el láser apagado y el host cree TX habilitado hasta el próximo cambio (anotado, no se cambia).
- A4: `start.S` fija EBase (CP0 $15 sel 1) a `_vectors` (load+0x1000) antes que nada; los vectores TLB-refill/general/interrupción saltan a `park`, que hace DIRCLR de gpio1 bits 7|8 (libera SDA/SCL) y queda en `wait`. No cubre cache error (usa alias uncached). `sfp_vpe.c` fija VPEControl.TargTC = TCBind.CurTC antes de cualquier `mftc0/mttc0`.
- A5: `host_quirk` por defecto **0** (UCI `host_quirk '1'` lo activa). Con 1: vendor `HUAWEI` / PN `MA5671A`, el host aplica el quirk (ignora TX_FAULT/LOS) y agrega **2500BASE-X**; phylink elegirá 2500base-x, así que el SerDes del stick tiene que estar a 2.5G (sin validar).
- M1: re-chequeo de SDA/SCL tras limpiar IRNCR (hasta 4 repeticiones). M2 pendiente. M3: `usleep(50 ms)` tras `processing=0` en reload. M4: `mod-def` se afirma al final del probe (después de que `inst[1].tag==1`, espera <=100 ms) y se suelta en remove; el probe falla y detiene VPE1 si el firmware no arranca. M6: ioctl 12 usa el mailbox fijo (no `bridge`).
- ABI: `gap[2]` de la mailbox pasó a `u16 scl_to_units` (mismo offset 0x486 y tamaño 0x494).

### F3b: plan de lectura de registros para el primer arranque (A4)
Con el stick FUERA del host, kmod con `processing_enable=0` (sin daemon): desde un módulo de depuración (o `printk` temporal en el kmod) hacer, con `dmt/dvpe` + `settc`, y volcar antes y después de `vpe1_sw_start`: VPEControl, VPEConf0, VPEOpt, Status, EBase, TCBind, TCStatus de VPE0 (TC0) y VPE1 (TC1). Esperado tras el arranque: VPE1.EBase = 0x83f01000, VPE1.VPEControl.TargTC = 1, VPE1.VPEOpt = 0x700, VPE1.VPEConf0 bit16 = 0, VPE0.VPEConf0 bit16 = 0 y VPE0.VPEOpt con bit 11 (lo deja el kmod) y **sin** que VPE1 los haya pisado. Si VPE0 cambió después del arranque, TargTC no apuntaba a TC1.

### F3b: pendientes
M2 (IRQ gpio1 en VPE0), M5 (carrera wr_seen, cubierta por la conciliación por nivel), M6 resto (request_firmware sin reintento), M7 (efectos de MIPS_VPE_LOADER en el resto del kernel: confirmar tras `kernel_oldconfig`), BAJOS (ioctl con access_ok fallido, persistencia de A2[110] en flash en cada write del host), medir timing con analizador lógico contra el Omnia, validar SerDes 2.5G para `host_quirk=1`.

### Estado O3 (30-10)

El probe MPS `-145` se atribuyó a accesos MMIO con swap y se corrigió con `__raw_readl/writel`. El firmware y su pila tienen límite de 128 KiB para no invadir ramoops (`0x03f20000`). El diagnóstico de TC1 ahora restaura `TCHalt` tras leer el PC. Falta validar en HW que VPE1 arranque y que el host lea A0/A2 y DDM; la colisión de MOD-DEF0 con TX de ASC0 sigue abierta.
