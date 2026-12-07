#!/usr/bin/env python3
"""Exercise the init's fw_env.config generation without /proc/mtd or /etc."""

from pathlib import Path
import subprocess
import tempfile


init = (Path(__file__).parent / "../files/gpon-identity.init").read_text()
function = init.split("ensure_fw_env() {\n", 1)[1].split("\n}\n", 1)[0]

for name in ("u-boot-env", "uboot_env", "Env"):
    with tempfile.TemporaryDirectory() as directory:
        mtd = Path(directory) / "mtd"
        config = Path(directory) / "fw_env.config"
        mtd.write_text(f'mtd1: 00080000 00010000 "{name}"\n')
        script = "ensure_fw_env() {\n" + function + "\n}\nensure_fw_env\n"
        script = script.replace("/proc/mtd", str(mtd))
        script = script.replace("/etc/fw_env.config", str(config))
        subprocess.run(["sh", "-c", script], check=True)
        assert config.read_text().splitlines()[1:] == [
            "/dev/mtd1 0x0 0x10000 0x00010000",
            "/dev/mtd1 0x40000 0x10000 0x00010000",
        ], name
