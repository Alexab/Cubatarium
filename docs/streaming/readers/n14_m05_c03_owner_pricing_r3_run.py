"""Corrected typed deque-proxy source; r1/r2 failures retained."""
from pathlib import Path
import runpy
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_c03_owner_pricing_run.py')))
ctx['main'].__globals__['B']=ctx['H']/'n14-m05-c03-owner-pricing-r3'
ctx['main']()
