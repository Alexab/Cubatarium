"""Join selected Release measurements by lifetime. No cross-phase sum."""
from copy import deepcopy
from a09_a10_checkpoint import D, Path, json, read, require, pinned


def evidence(entry, name):
    ref, = (r for r in entry["logs"] if Path(r["path"]).name == name)
    return pinned(ref)


def images(snapshot, expected):
    require(snapshot["status"] == "PASS" and not any(snapshot[k] for k in
            ("overflow", "failed_queries", "images_without_storage", "names_without_object")), "image query")
    seen, formats, total = set(), [], 0
    for image in snapshot["images"]:
        key = image["target"], image["name"]
        size, bits = image["width"], image["bits_per_sample"]
        require(key not in seen and key[1] and image["height"] == size and
                image["depth"] == image["samples"] == 1 and len(image["levels"]) == 1, "identity")
        seen.add(key)
        formats.append((size,bits))
        amount = size * size * bits // 8
        require(image["logical_bytes"] == amount == image["levels"][0]["logical_bytes"], "extent")
        total += amount
    require(sorted(formats) == sorted(expected) and total == snapshot["logical_bytes"], "attachments")
    return total


def fixture(t, refs):
    icon, gui = t["creature_item_icon_owner"], t["gui_gpu_storage"]
    require(t["status"] == icon["status"] == gui["status"] == "PASS", "Release")
    stage = icon["staging"]
    peak = stage["offsets"] + max(stage["vertex_request"], stage["index_request"])
    require(peak == stage["verified_peak"] and stage["order_verified"] and
            stage["refusal_retries"] == 3, "stage overlap")
    for kind, field in (("vertex","vertices"),("index","indices")):
        size = stage[field]
        require(size == icon["item_surface_"+kind+"_bytes"] and
                stage[kind+"_request"] == size + (39 if size >= 4096 else 0), "upload bytes")
    owners = t["preview_gpu_storage"]["model_join"]
    require(owners["retired"] and owners["combined"] == owners["inspection"] + owners["gameplay"]
            and owners["controls"] > 0, "owners")
    loader = t["visual_loader_construction"]
    overlap = loader["item_overlap"]
    require(overlap["retired"] and overlap["combined_peak"] == overlap["retained"] + 2*overlap["single_peak"]
            and overlap["returned"] == 3*overlap["retained"] == 3*loader["item_returned_requested"],
            "controlled decode")
    for key, actual in (("ITEM_STAGE",stage),("ITEM_GENERATION",icon["generations"]),
                        ("PREVIEW_JOIN",owners),("ITEM_OVERLAP",overlap),("LAB_PAIR",overlap)):
        require(refs[key]["result"] == [actual,actual], key)
    for view in refs["ITEM_VIEW"]["result"]:
        require(view["after"] == loader["item_peak_requested"] and view["join"] == owners and
                view["returned"] == overlap["retained"], "view")
    require(gui["glyph_overlap_bytes"] == gui["old_glyph_bytes"] + gui["new_glyph_bytes"] and
            gui["retired_old_glyphs"] == gui["old_glyphs"] and gui["failed_font_preserved"], "glyph")
    buffers = {}
    for key in ("initial","small","grown","after_gui_shutdown","retired"):
        snap = gui[key]
        require(snap["status"] == "PASS" and not snap["shared_across_roles"] and
                snap["logical_bytes"] == sum(x["logical_bytes"] for x in snap["roles"].values()), "GUI stores")
        buffers[key] = snap["logical_bytes"]
    require(not buffers["retired"] and gui["bindings_restored"], "GUI retirement")
    def pair(size):
        return [(size,32),(size,24)]
    content = t["content_preview_owner"]["target_gpu_overlap"]
    targets = {key:images(content[key], expected) for key,expected in (
        ("refused_resize",pair(64)+pair(256)), ("successful_resize",pair(64)+pair(512)),
        ("temporary_color",pair(512)+[(512,32)]))}
    for key in ("rejected","retry"):
        targets["creature_"+key] = images(icon["temporary_depth"][key],pair(256)+pair(128))
    lab = icon["lab_targets"]
    require(lab["logical_peak"] == (1280*720+512*512)*7 and lab["transferred_bytes"] == 512*512*4
            and refs["LAB_TARGET"]["trials"] == [lab,lab], "lab transfer")
    return dict(cpu_requests=dict(controlled_decode=overlap,model_owners=owners,staging=stage),
                logical_gl=dict(gui_buffers=buffers,glyph_change=gui["glyph_overlap_bytes"],
                                targets=targets,lab=lab,vertex_store=stage["vertices"],index_store=stage["indices"]))


def native(lab, refs):
    output = lab["panel_outputs"]
    require(lab["passed"] and lab["studio_passed"] and lab["baseline"] == lab["closed"] and
            lab["retired_images"] == lab["lab_images"] and output["retired_pairs"] == 3 and
            output["rejections"] == 1 and output["refused_panel_empty"], "retirement")
    require(lab["pairs"] == refs["LAB_PAIR"]["pairs"] and len(output["rows"]) == 20, "pairs")
    displayed = [False,False]
    for i, row in enumerate(output["rows"]):
        panel = i % 2
        pair = lab["pairs"][min(i//4,3)]
        require(row["panel"] == panel and row["id"] == pair["id"] and
                row["outputs"] == 1+sum(displayed) and row["output_bytes"] == row["outputs"]*512*512*4,
                "publication")
        require(row["models"] == (1 if i < 16 and i%4 == 0 else pair["models"]) and
                0 < row["detached_payload"] <= pair["payload_bytes"] and row["buffer_bytes"] > 0,
                "panel assets")
        displayed[panel] = i != 16
    require(all(displayed) and output == refs["LAB_OUTPUT"]["outputs"], "retry")
    return output


def main():
    spec = read(D/"S4_02_A09_LAB_LEDGER_2026_12_13.json")
    refs = {k:pinned(v) for k,v in spec["inputs"].items()}
    first, repeat = [evidence(refs["LAB_TARGET"],k+".json") for k in ("first","repeat")]
    phases = fixture(first,refs)
    require(phases == fixture(repeat,refs), "repeat")
    lab = evidence(refs["LAB_OUTPUT"],"lab.json")
    output = native(lab,refs)
    rejected = []
    for reason, path in (("stage overlap","creature_item_icon_owner.staging.verified_peak"),
                         ("owners","preview_gpu_storage.model_join.combined"),
                         ("extent","content_preview_owner.target_gpu_overlap.temporary_color.images.0.logical_bytes"),
                         ("glyph","gui_gpu_storage.retired_old_glyphs"),
                         ("publication","panel_outputs.rows.17.outputs"),
                         ("retirement","panel_outputs.retired_pairs")):
        is_lab = path.startswith("panel_outputs")
        data = deepcopy(lab if is_lab else first)
        target = data
        *keys,last = path.split(".")
        for key in keys:
            target = target[int(key) if key.isdigit() else key]
        if reason == "stage overlap":
            target[last] += min(target["vertex_request"],target["index_request"])
        else:
            target[last] -= 1
        try:
            (native if is_lab else fixture)(data,refs)
        except ValueError as exc:
            require(str(exc) == reason, "unexpected rejection")
            rejected.append(reason)
        else:
            raise AssertionError(reason)
    result = dict(release_fixture=phases,native_publication=output,rejected=rejected,
                  scope="Separate fixture phases and native rows. No aggregate peak or physical driver verdict.")
    (Path(spec["artifacts"])/"ledger.json").write_text(json.dumps(result,indent=2),encoding="utf8")
    print(rejected)


if __name__ == "__main__":
    main()
