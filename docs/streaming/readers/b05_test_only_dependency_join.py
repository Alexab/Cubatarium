"""Finite source/compiled-root proof for the test-only callback continuation fix."""
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET

R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
H=R/'build/desktop-msvc/s4-blockmerge-source'
B=H/'b05-test-only-dependency-join-r1'
NAME='src/Test/ColumnCoordinatorActualWriterFixture.h'


def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def ref(p):
    p=Path(p);data=p.read_bytes()
    return dict(path=str(p),sha256=hashlib.sha256(data).hexdigest(),bytes=len(data))
def verify(x):
    assert ref(x['path'])==x,x['path']
    return Path(x['path'])


def main():
    assert not B.exists()
    current=source_snapshot(R);record=read(R/'build/desktop-msvc/release-provenance.json')
    validate_record(record,current,R/'bin/Cubatarium.exe')
    old=read(H/'b05-c07-current-native57-r1/registration.json')['source']
    delta=sorted(p for p in set(current['files'])|set(old['files']) if current['files'].get(p)!=old['files'].get(p))
    assert delta==[NAME]
    previous=subprocess.check_output(['git','show','88ace1561ef8b30c430a8a6953c8ea005d50627a:'+NAME],cwd=R).decode('utf-8').replace('\r\n','\n')
    text=(R/NAME).read_text(encoding='utf-8')
    assert text.count('    out["attempt_request_sizes"]=sizes;\n')==1
    projected=text.replace('    out["attempt_request_sizes"]=sizes;\n','').replace('require(complete,"accepted original operation or unchanged-input retry before actual consumer observation");','require(prefix==-1&&complete,"accepted original positive before actual consumer observation");')
    assert projected==previous
    # Actual CMake/MSBuild canonical compile roots, then conservative local
    # quoted-include closure (includes in disabled branches are retained).
    projects=sorted((R/'build/desktop-msvc').glob('CubatariumObjects_*.vcxproj'))+[R/'build/desktop-msvc/Cubatarium.vcxproj']
    roots=set()
    for project in projects:
        tree=ET.parse(project)
        for node in tree.iter():
            if node.tag.rsplit('}',1)[-1]=='ClCompile' and 'Include' in node.attrib:
                value=node.attrib['Include'];assert '$(' not in value,value
                p=Path(value)
                if not p.is_absolute():p=(project.parent/p).resolve()
                if p.suffix.lower() in ('.cpp','.cc','.c','.cxx'):roots.add(p)
    assert roots and R/'src/Test/WorldOwnedStorageTest.cpp' not in roots
    visited=set();pending=list(roots)
    while pending:
        p=pending.pop()
        if p in visited:continue
        visited.add(p)
        if not p.is_file():continue
        data=p.read_text(encoding='utf-8-sig')
        for include in re.findall(r'^\s*#\s*include\s*"([^"\n]+)"',data,re.M):
            candidates=[p.parent/include,R/'src'/include,R/include]
            target=next((x.resolve() for x in candidates if x.is_file()),None)
            if target is not None and target.is_relative_to(R):pending.append(target)
    assert (R/NAME).resolve() not in visited
    assert R/'src/Test/ColumnCoordinatorSourceContextFixture.h' not in visited
    # Physical20/refusal817 selected CLI code is unchanged and does not invoke
    # the modified Run function. Entire physical fixture bodies are identical;
    # the only added JSON reporting and guard live in the callback-only Run.
    unchanged=[]
    for name in ['src/Test/WorldOwnedStorageTest.cpp','src/Test/CoordinatorPhysicalWriterFixture.h',
                 'src/Test/CoordinatorPipelineWriterFixture.h','src/Test/CoordinatorCoverageWriterFixture.h',
                 'src/Test/Native/CoordinatorPhysicalWriterCases.h','src/Test/Native/CoordinatorPipelineWriterCases.h',
                 'src/Test/Native/CoordinatorCoverageWriterCases.h','src/Test/ColumnCoordinatorSourceContextFixture.h']:
        assert current['files'][name]==old['files'][name]
        unchanged.append(ref(R/name))
    physical=[]
    for name in ['CoordinatorPhysicalWriterFixture.h','CoordinatorPipelineWriterFixture.h','CoordinatorCoverageWriterFixture.h']:
        data=(R/'src/Test'/name).read_text(encoding='utf-8')
        assert 'coordinator_actual_writer_fixture' not in data
        physical.append(name)
    native25=read(H/'b05-c07-current-native57-r1/physical25-independent-verification.json')
    assert len(native25['cases'])==25
    cb=read(H/'b05-current-callback120-r3/independent-verification.json')
    assert cb['current_positions']==120 and cb['current_positive_cases']==31
    B.mkdir()
    shutil.copy2(R/'bin/Cubatarium.exe',B/'current-Cubatarium.exe')
    shutil.copy2(R/'build/desktop-msvc/release-provenance.json',B/'release-provenance.json')
    result=dict(status='PASS_TEST_ONLY_SOURCE_DELTA_NATIVE25_NATIVE15_PHYSICAL817_DEPENDENCY_REUSE',
                reader=ref(__file__),source_delta=delta,current_source=current,
                canonical_projects=[ref(x) for x in projects],canonical_compile_roots=[str(x) for x in sorted(roots)],
                canonical_local_include_closure=[str(x) for x in sorted(visited)],
                changed_test_header_excluded_from_canonical_compile=True,
                unchanged_selected_physical_and_context_sources=unchanged,
                current_callback31_and120=ref(H/'b05-current-callback120-r3/independent-verification.json'),
                retained_native25=ref(H/'b05-c07-current-native57-r1/physical25-independent-verification.json'),
                retained_native15=ref(H/'b05-current-native15-r2/independent-verification.json'),
                retained_physical817=ref(H/'b05-current817-r3/independent-membership-verification.json'),
                new_provenance=ref(B/'release-provenance.json'),new_executable=ref(B/'current-Cubatarium.exe'),
                identity_rule='Old actual EXE/source/provenance identities remain immutable. Current selected logical paths qualify by unchanged tracked production/native/toolchain/build inputs and canonical include exclusion, not by relabeling historical runs. Generated build-version metadata can differ; remaining GPU32 execute the refreshed actual canonical binary.',
                C07_complete=False,C08_complete=False,B05_complete=False,full_S0_S6_complete=False)
    for key in ('retained_native25','retained_native15','retained_physical817'):verify(result[key])
    assert source_snapshot(R)==current
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(result['status'])


if __name__=='__main__':main()
