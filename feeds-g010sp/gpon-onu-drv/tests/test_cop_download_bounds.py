#!/usr/bin/env python3
"""Regression check for bounds before remapping loaded TSE labels."""
from pathlib import Path

source = (Path(__file__).resolve().parents[1] / "src/src/drv_onu_gpe.c").read_text()
body = source.split("enum onu_errorcode gpe_cop_download(", 1)[1].split(
    "enum onu_errorcode gpe_sce_version_get(", 1
)[0]
assert "cop_label_idx < ONU_GPE_COP_LABEL_MAX" in body
assert "id >= IF_LABEL_MAX" in body
assert "return COP_INIT_ERR" in body
