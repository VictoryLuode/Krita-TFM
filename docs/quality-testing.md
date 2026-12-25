# Testing the quality candidate

Primary verification uses Python 3.13 and Qt5. Install test tools through the
declared requirements, without changing Krita's bundled Python environment:

```powershell
uv run --no-project --python 3.13 --with-requirements requirements-test.txt python scripts/test.py --suite unit --locale both
uv run --no-project --python 3.13 --with-requirements requirements-test.txt python scripts/test.py --suite host --locale both --krita-root <installed-krita>
uv run --no-project --python 3.13 --with-requirements requirements-test.txt python scripts/test.py --suite native --krita-root <installed-krita> --model <BiRefNet-lite-F16.gguf>
```

`unit` runs ordinary Python/Qt tests. `host` is explicitly an **offline** check
against the installed Qt bindings with isolated/mock host APIs. It is not a
running Krita session. `native` compiles actual algorithms and links current
production objects against the installed Krita libraries. It also executes
the Vulkan worker on an available GPU. AI inference requires an explicit model;
without it that case is skipped, not passed. `experimental` contains unregistered
Relight research and is not production filter coverage; see `docs/relight-research.md`.

XML, text logs and machine-readable summaries are written below
`build/test-results/`. Missing entire environments return an unavailable status
and a nonzero exit; skipped cases remain visible in XML and summaries.

Additional checks include corrupt/changed build batches, partial publication,
worker protocol faults, cancellation during pipe backpressure, network deadlines,
parent/child process cleanup, and asset rename/move/scroll/selection preservation.
Shader and metadata checks can be run independently:

```powershell
python scripts/generate_filter_metadata.py --check
python native/fx/compile_shaders.py --all --check
python scripts/smoke_search_providers.py
```

`smoke_search_providers.py` is an offline Backend wiring check with stub Google/
Pinterest drivers (no browser, no network).

## Live host boundary

Run `tests/quality_host_probe.py` only as a temporary plugin in an isolated
Krita installation with its own OS profile. Windows Qt5 can resolve Known
Folders outside redirected APPDATA and LOCALAPPDATA directories. In this
case `scripts/host_acceptance.py` stops before starting Krita. Use a disposable
OS environment with a clean user profile for this test.

The probe runs on generated documents. It checks four channel depths,
native preview, apply, cancellation, undo, redo, Last Used settings, asset
placement, nested masks, selection refinement, a second window and a
controlled image search result. Its program inventory covers the resource
files and both native plugin files. The sandbox uses CPU rendering and a
software canvas. The native suite separately exercises Vulkan on real hardware.

Pass the completed `result.json` to `scripts/validate_candidate.py` using
`--live-evidence`. The validator rejects a mismatched build, different probe,
different deployed bytes, missing mandatory checks or reported failures.
A run without the optional file keeps `passed_with_live_host_gap` in the
validation report. The live probe uses an offline provider fixture. External
provider availability, pressure-sensitive tablet input and extended drawing
sessions need separate checks.

## Test discipline

The original source/binary snapshot is preserved under `build/quality-baseline/`.
U8 compatibility uses byte comparisons; expected Temperature
Tint corrections are recorded separately. Float tests use absolute/relative
tolerances, gradient-level counts, transparent pixels and signed/HDR ranges.
An emitted PNG is only a display preview: raw numeric fixtures remain authoritative
for float/HDR assertions. Performance reports state fixture, hardware, sample
count, and cold-cache meaning. Do not rerun broad suites after a pass unless a
new change or unresolved result justifies it.
