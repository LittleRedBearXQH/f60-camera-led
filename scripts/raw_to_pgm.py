#!/usr/bin/env python3
"""Convert unpacked little-endian RAW10 words to a grayscale PGM for inspection."""
import argparse,array,sys
from pathlib import Path
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('input',type=Path);p.add_argument('output',type=Path)
p.add_argument('--width',required=True,type=int);p.add_argument('--height',required=True,type=int)
p.add_argument('--auto-levels',action='store_true',help='Stretch the 1st–99th percentiles for a diagnostic preview; does not change the RAW file')
a=p.parse_args()
data=a.input.read_bytes()
if a.width<=0 or a.height<=0 or len(data)!=a.width*a.height*2:
    p.error('Expected exactly width * height * 2 bytes; check dimensions and DMA stride')
values=array.array('H');values.frombytes(data)
if sys.byteorder!='little':values.byteswap()
if max(values)>1023:
    p.error('Values exceed RAW10 range; inspect packing/stride instead of silently masking data')
print(f'pixels={len(values)} min={min(values)} max={max(values)} mean={sum(values)/len(values):.2f}')
if a.auto_levels:
    hist=[0]*1024
    for value in values:hist[value]+=1
    def percentile(frac):
        total=0
        for value,count in enumerate(hist):
            total+=count
            if total>=len(values)*frac:return value
        return 1023
    low=percentile(.01);high=max(low+1,percentile(.99))
    preview=bytes(max(0,min(255,(value-low)*255//(high-low))) for value in values)
    a.output.write_bytes(f'P5\n{a.width} {a.height}\n255\n'.encode()+preview)
    print(f'Diagnostic contrast stretch: {low}..{high}; {a.output}')
    sys.exit(0)
if sys.byteorder=='little':values.byteswap()
a.output.write_bytes(f'P5\n{a.width} {a.height}\n1023\n'.encode()+values.tobytes())
print(a.output)
