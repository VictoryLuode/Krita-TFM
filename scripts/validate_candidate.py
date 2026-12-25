"""Bind the production acceptance suites to one complete candidate batch."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import time

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from build_artifacts import validated_current, write_json, resource_inventory, digest


def program_hashes(batch):
    files = {"resource/" + rel: digest(src)
             for src, rel in resource_inventory(ROOT, batch / "tfm_color_range.dll")}
    for name in ("kritatfm.dll", "tfm_vulkan_worker.exe"):
        files["native/" + name] = digest(batch / name)
    return files


def verify_live_evidence(path, batch, manifest):
    """Accept completed isolated Krita runs only for this probe and program set."""
    data = json.loads(path.read_text(encoding='utf-8'))
    if (data.get("status") != "passed" or data.get("failures") or data.get("error")
            or data.get("batch_id") != manifest["batch_id"]
            or data.get("probe_sha256") != digest(ROOT / "tests/quality_host_probe.py")
            or data.get("program_sha256") != program_hashes(batch)):
        raise ValueError("Incomplete or mismatched live Krita evidence")
    checks = data.get("checks", [])
    required = {"candidate Python package loaded", "all native filters registered",
                "native filter undo", "native filter redo", "cancel preview preserves pixels",
                "preview and final projection match", "Bloom preview modes differ",
                "local adjustment coverage preserved", "nested group mask coverage preserved",
                "group projection matches", "one undo removes the complete inserted group",
                "combined mask matches preview", "existing selection kept",
                "search UI integrates in live host", "return to original window",
                "negative offsets keep raw paint and mask pixels"}
    required.update(depth+" native paint asset byte equality" for depth in ("U8","U16","F16","F32"))
    if (any(item.get("status") != "passed" for item in checks)
            or not required.issubset({item.get("name") for item in checks})):
        raise ValueError("Incomplete or failed live Krita checks")
    return dict(status="passed", checks=len(checks), krita=data["krita"], qt=data["qt"],
                scope="Isolated Krita with generated documents", backend=data["backend"],
                program_files=len(data["program_sha256"]), probe_sha256=data["probe_sha256"],
                evidence_sha256=digest(path))



def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--krita-root',type=Path,required=True)
    parser.add_argument('--model',type=Path,required=True)
    parser.add_argument('--live-evidence', type=Path, help='Successful isolated Krita result.json for this exact batch')
    args=parser.parse_args()
    if sys.version_info[:2]!=(3,13):parser.error('Run with the declared Python 3.13 test environment')
    _batch,manifest=validated_current(ROOT)
    output=ROOT/'build/test-results/candidate-validation.json'
    report={'schema_version':1,'batch_id':manifest['batch_id'],'status':'running','suites':[],
            'live_host':{'status':'unverified','reason':'Windows Known Folder profile isolation unavailable; no daily-host test was performed'},
            'external_search_provider':{'status':'unverified','reason':'Network regression used a local controlled server'}}
    write_json(output,report)
    started=time.monotonic()
    try:
        # Detect stale or incomplete live evidence before starting the expensive suites.
        initial_live = verify_live_evidence(args.live_evidence, _batch, manifest) if args.live_evidence else None
        for command in ([sys.executable,'scripts/generate_filter_metadata.py','--check'],
                        [sys.executable,'native/fx/compile_shaders.py','--all','--check']):
            subprocess.run(command,cwd=ROOT,check=True)
        for suite in ('unit','host','native'):
            subprocess.run([sys.executable,'scripts/test.py','--suite',suite,'--locale','both',
                            '--krita-root',str(args.krita_root),'--model',str(args.model)],cwd=ROOT,check=True)
            summary=json.loads((ROOT/f'build/test-results/{suite}-summary.json').read_text(encoding='utf-8'))
            report['suites'].extend(summary)
            if any(row['status']!='passed' for row in summary):
                raise RuntimeError('Candidate validation requires explicit full production coverage: '+suite)
        if validated_current(ROOT)[1]['batch_id']!=manifest['batch_id']:
            raise RuntimeError('Candidate changed during validation')
        if args.live_evidence:
            if digest(args.live_evidence) != initial_live['evidence_sha256']:
                raise ValueError("Live Krita evidence changed during validation")
            report['live_host'] = verify_live_evidence(args.live_evidence, _batch, manifest)
            report['status'] = 'passed'
        else:
            report['status']='passed_with_live_host_gap'
    except Exception as error:
        report['status']='failed';report['error']=str(error)
        raise
    finally:
        report['seconds']=time.monotonic()-started
        write_json(output,report)
    print('VALIDATED_CANDIDATE',manifest['batch_id'],report['status'])


if __name__=='__main__':main()
