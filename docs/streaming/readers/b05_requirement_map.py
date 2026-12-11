"""Current source navigation and explicit B05 requirement/evidence joins.

This map does not replace independent allocation/consumer qualification.
"""
import collections
import hashlib
import json
from pathlib import Path
import re
import subprocess

R = Path(__file__).resolve().parents[3]
D = R/'docs/streaming'
B = R/'build/desktop-msvc/s4-blockmerge-source'


def read(p):
    return json.loads(Path(p).read_text(encoding='utf-8-sig'))


def ref(p):
    data = Path(p).read_bytes()
    return dict(path=str(p), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())


def main():
    contract = read(D/'S4_02_A05_N14_M04_II_B05_COORDINATOR_WRITERS_CONTRACT_2026_12_11.json')
    oldpath = B/'a05-n14-m04-b05-coordinator-source-r2/current-inventory.json'
    old = read(oldpath)['callsites']
    apis = sorted({row['api'] for row in old})
    rows = []
    names = subprocess.check_output(['git','ls-files','src'],cwd=R,text=True).splitlines()
    for name in names:
        if name.startswith('src/Test/') or Path(name).suffix not in ('.h','.cpp'):
            continue
        text = (R/name).read_text(encoding='utf-8-sig')
        aliases = {'ColumnRecords'}
        aliases.update(re.findall(r'(?:auto|UColumnRecordStore)\s*[&*]?\s*(\w+)\s*=\s*[^;\n]*GetColumnRecords\s*\(\s*\)\s*;',text))
        pattern = r'(?:GetColumnRecords\s*\(\s*\)|\b(?:'+'|'.join(sorted(aliases))+r')\b)\s*\.\s*('+'|'.join(apis)+r')\s*\('
        for hit in re.finditer(pattern,text):
            line = text.count('\n',0,hit.start())+1
            code = text.splitlines()[line-1].strip()
            if code.startswith('//'):
                continue
            rows.append(dict(path=name,line=line,api=hit.group(1),text=code,
                             category='gated_probe' if name.startswith('src/App/Platform/') else 'runtime'))
    assert len(rows)==42
    key = lambda row:(row['path'],row['api'])
    assert collections.Counter(map(key,rows)) == collections.Counter(map(key,old))
    for name in {row['path'] for row in rows}:
        assert [x['api'] for x in rows if x['path']==name] == [x['api'] for x in old if x['path']==name]
    runtime = [x for x in rows if x['category']=='runtime']
    gated = [x for x in rows if x['category']=='gated_probe']
    coordinator = [x for x in rows if x['path']=='src/World/Streaming/ChunkEmergeCoordinator.cpp']
    assert len(runtime)==30 and len(gated)==12 and len(coordinator)==9
    operations = read(D/'S4_02_A05_N14_M04_II_B05_ACTUAL_OPERATIONS_2026_12_11.json')['cases']
    bindings = []
    for source, requirement in zip(coordinator,contract['mapped_callsites']):
        assert source['api']==requirement['api']
        cases = [x['id'] for x in operations if requirement['id'] in x['rows']]
        assert cases
        bindings.append(dict(id=requirement['id'],source=source,cases=cases,
                             requirement=requirement['gate'],scope='Current callback/physical/native receipts retain distinct execution obligations'))
    # This entire diagnostic file is byte-equivalent after LF normalization;
    # the explicit unknown alternatives remain classifications, not supported producers.
    probe = 'src/App/Platform/TerrainSaveFailureProbe.h'
    historical = subprocess.check_output(['git','show','50ecb3a71394851d1b0e3c77083de016863a7125:'+probe],cwd=R).decode('utf-8')
    assert historical.replace('\r\n','\n') == (R/probe).read_text(encoding='utf-8')
    diagnostics = []
    for source, requirement in zip(gated,contract['gated_diagnostic_rows']):
        assert source['path']==probe and source['line']==requirement['baseline_line'] and source['api']==requirement['api']
        diagnostics.append(dict(id=requirement['id'],source=source,
                                classification=requirement['classification'],
                                disposition='RETAIN_EXPLICIT_UNKNOWN_OR_ACTUAL_UPSTREAM_DOMINANCE',
                                supported_normal_cold_producer=False))
    files = {
        'C01':'S4_02_A05_N14_M04_II_B05_COORDINATOR_SOURCE_PROGRESS_2026_12_11.json',
        'C02':'S4_02_A05_N14_M04_II_B05_COORDINATOR_BASELINE_2026_12_11.json',
        'C03':'S4_02_B05_C08_EVIDENCE_INVENTORY_R3_2026_12_11.json',
        'C04':'S4_02_B05_C08_CURRENT_PHYSICAL_PROGRESS_2026_12_11.json',
        'C05':'S4_02_A05_N14_M04_II_B05_ACTUAL_OPERATIONS_2026_12_11.json',
        'C06':'S4_02_B05_C06_CONTROLS_ACCEPTANCE_2026_12_11.json',
        'C07':'S4_02_B05_C07_CURRENT_NATIVE15_PROGRESS_2026_12_11.json',
    }
    gates = [dict(id=x['id'],requirement=x['gate'],evidence=ref(D/files[x['id']]) if x['id'] in files else None,
                  disposition='FINAL_AGGREGATE_OPEN' if x['id']=='C08' else 'DEPENDENCY_JOINS_OPEN' if x['id']=='C07' else 'MAPPED_REQUIRES_INDEPENDENT_C08_RECHECK') for x in contract['finite_cases']]
    result = dict(status='PASS_CURRENT42_SOURCE_NAVIGATION_REQUIREMENT_MAP_AGGREGATE_OPEN',
                  contract=ref(D/'S4_02_A05_N14_M04_II_B05_COORDINATOR_WRITERS_CONTRACT_2026_12_11.json'),
                  prior_inventory=ref(oldpath),reader=ref(__file__),source_files=[ref(R/p) for p in sorted({x['path'] for x in rows})],
                  physical_rows=rows,coordinator_rows=bindings,gated_rows=diagnostics,finite_gates=gates,
                  physical_count=42,runtime_count=30,gated_count=12,
                  B05_complete=False,C07_complete=False,C08_complete=False,full_S0_S6_complete=False)
    output = B/'b05-c08-requirement-map-r1'
    output.mkdir(exist_ok=False)
    (output/'map.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(result['status'])


if __name__=='__main__':
    main()
