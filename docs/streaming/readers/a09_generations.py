"""Verify W38-W50 scoped Release evidence, preserving independent route failures."""
from a09_visual_join import D, Path, read, digest, verified, json


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    root = Path("build/desktop-msvc/a09-generations")
    join = read(D / "S4_02_A09_VISUAL_JOIN_PROGRESS_2026_12_13.json")["result"]
    for name, sha in join["inputs"].items():
        assert digest(D / name) == sha
    assert join["foot_observations"] == 240
    rows = join["rows"]
    assert set(rows) == {f"W{i}" for i in range(38,51)}
    assert len({r["section"] for r in rows.values()}) == 13
    for key, row in rows.items():
        cert = D / row["certificate"]
        assert cert.name.startswith("S4_02_E12_" + key + "_")
        assert digest(cert) == row["sha256"] and "PASS_E12_OPEN" in read(cert)["status"]
    output = {}
    for case in ("first", "repeat"):
        path = root / (case + ".json")
        report = read(path)
        assert report["status"] == "PASS" and report["selected_final_live"] == 0
        assert all(report[r["section"]]["status"] == "PASS" for r in rows.values())
        rigid, local = report["rigid_model_source"], report["status_catalog_owner"]
        assert rigid["overlap_peak"] == rigid["cold"]["peak"] + rigid["detached_bytes"]
        assert local["status"] == "PASS" and local["override_replacement_recovered"]
        assert local["overlap_peak"] == local["cold"]["peak"] + local["local_table_bytes"]
        shared = report["shared_visual_sources"]["generation_overlap"]
        assert [x["old_first"] for x in shared] == [True, False]
        assert all(x["refusal_recovered"] and x["peak"] == x["window"] + x["detached"] for x in shared)
        fs = report["visual_filesystem_sources"]
        assert fs["status"] == "PASS" and fs["handles_restored"] and fs["overflow_rejected"]
        output[case] = dict(sha256=digest(path), rigid=rigid, local=local, shared=shared)
    (root / "joined.json").write_text(json.dumps(dict(rows=rows, reports=output), indent=2))
    print("PASS 13 scoped rows x 2 Release reports")


if __name__ == "__main__":
    main()
