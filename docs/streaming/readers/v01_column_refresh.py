"""Replay the same R25 timing and R21 historical comparison for R26."""
from v01_column_stages import D, read, verified, stages, main

if __name__ == "__main__":
    contract = D/"S6_V01_LAUNCH_R26_2026_12_16.json"
    spec = read(contract)
    stages(dict(spec, prior=read(verified(spec["prior"]))["prior"]))
    main(contract)
