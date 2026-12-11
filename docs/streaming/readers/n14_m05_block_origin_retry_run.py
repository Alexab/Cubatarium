"""Retry after making the repair header self-contained; r1 compile failure retained."""
from pathlib import Path
import runpy
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_block_origin_run.py')))
ctx['main'].__globals__['B']=ctx['H']/'n14-m05-block-origin-r2'
ctx['main']()
