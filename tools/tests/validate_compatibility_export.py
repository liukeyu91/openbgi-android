#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Independent ZIP/JSON validation of the synthetic Java export fixture."""
import json
from pathlib import Path
import sys
import zipfile

path=Path(sys.argv[1])
with zipfile.ZipFile(path) as archive:
    names=archive.namelist()
    assert names==['manifest.json','compatibility.json'],names
    assert not any(info.filename.startswith('/') or '..' in Path(info.filename).parts for info in archive.infolist())
    manifest=json.loads(archive.read('manifest.json'))
    report=json.loads(archive.read('compatibility.json'))
    combined='\n'.join(archive.read(name).decode('utf-8') for name in names)
    for secret in ('SECRET','PRIVATE_DIALOGUE','DIALOGUE_SENTINEL','SAVE_BYTES','SAVE_GDB_BYTES','RESOURCE_BYTES','C:/Users','/home/private'):
        assert secret not in combined,secret
    assert manifest and report
    print('PASS independent ZIP entries, JSON decoding and sensitive-marker exclusion')
