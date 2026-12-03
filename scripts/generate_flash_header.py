#!/usr/bin/env python3
"""Generate recovered operations from the independently executed stock ELF."""
import json
from pathlib import Path
traces=json.loads(Path('/work/output/flash-traces.json').read_text())
dest=Path('/work/src/f60-flash')
dest.mkdir(exist_ok=True)
out=['/* Generated from stock ARM64 module; see flash-traces.json for offsets. */']
for short in ('probe','cfg_value_torch','open_torch','close_torch'):
    t=next(x for x in traces if x['function']=='sprd_flash_ump9620_'+short and x['ledmask']==1 and x['element']==0)
    out.append('static const struct f60_op stock_'+short+'[] = {')
    for row in t['trace']:
        if 'op' not in row:continue
        out.append('    { %s, %s, %s, %s }, /* .text+%s */'%(row['reg'],row.get('mask','0xffffffff'),row['value'],'true' if row['op']=='regmap_write' else 'false',row['pc']))
    out.append('};')
(dest/'stock_sequences.h').write_text('\n'.join(out)+'\n')
(dest/'Makefile').write_text('obj-m := f60_ump9620_torch.o\n')
