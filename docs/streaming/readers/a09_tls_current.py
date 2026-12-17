"""Join the two W57 fixtures and the current desktop's own TLS observation."""
import json
from pathlib import Path
import sys

from a09_a10_checkpoint import require, read
from a09_stack_overlap import run as check_stacks


def verify_fixture(row):
    require(row["status"] == "PASS" and row["registered_threads"] == 3 and
            row["observed_threads"] == 4, "fixture cohort")
    data = row["block_data_bytes_main_workers_foreign"]
    cost = row["heap_entry_overhead_bytes_main_workers_foreign"]
    width = row["template_raw_per_thread"] + row["template_zero_fill_per_thread"]
    require(len(data) == len(cost) == 4 and min(data) >= width > 0, "template")
    require(row["registered_block_data_bytes"] == sum(data[:3]) and
            row["largest_registered_block_data_bytes"] == max(data[:3]) and
            row["registered_heap_entry_overhead_bytes"] == sum(cost[:3]) and
            row["registered_template_payload_bytes"] == 3 * width, "distinct registered backing")
    require(row["worker_blocks_after_join"] == 0 and
            row["main_block_data_bytes_after_join"] == data[0] and
            row["duplicate_block_rejected"] and row["stale_same_count_cohort_rejected"], "lifetime")


def verify(folder):
    cases = [read(folder / name) for name in ("first.json", "repeat.json")]
    for case in cases:
        verify_fixture(case)
    native = folder / "native"
    stack = check_stacks(native)
    row = read(native / "flight_sim_report.json")["native_thread_stacks_after_loop"]
    tls = row["windows_executable_tls_heap"]
    crt = row["linked_crt_thread_storage"]
    linked = row["linked_executable_thread_template"]
    for entry in (row, tls, crt, linked, row["crt_locale_storage"]):
        require(entry["status"] == "PASS", "runtime observation")
    n = row["registered_threads"]
    require(n == row["matched_threads"] == tls["registered_threads"] == tls["sampled_threads"]
            == crt["primary_scopes"] == linked["registered_threads"] and n > 0, "registered cohort")
    width = linked["initialized_per_thread"] + linked["zero_fill_per_thread"]
    require(width > 0 and width * n == linked["payload_bytes"] == tls["template_payload_bytes"]
            == crt["exe_tls_template_payload"] and not linked["add_to_loader_backing"], "template alias")
    data = tls["block_data_bytes_including_template"]
    largest = tls["largest_block_data_bytes"]
    require(width <= largest and (n - 1) * width + largest <= data <= n * largest and
            data - width * n == tls["above_template_data_bytes"] and
            tls["heap_entry_overhead_bytes"] >= 0 and not tls["whole_runtime_complete"], "data extent")
    return dict(cases=cases, stack=stack, desktop=tls, unregistered=row["unregistered_process_threads"],
                charged_once=data + tls["heap_entry_overhead_bytes"],
                scope="Registered executable TLS at the after-loop observation only. Template included. "
                      "No bound on other modules, transitions, fibers, allocator slack or process memory.")


if __name__ == "__main__":
    print(json.dumps(verify(Path(sys.argv[1])), indent=2))
