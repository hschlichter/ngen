# Test the result of an RPC call

**Status. Landed.** [ADR 117](adr/0117_check_rpc_replies_in_test_steps.md) records the decision.

## Current state

`parseStep` returns before it reads `expect` on a call (`src/testrunner/testcase.cpp:19–30`). `TestRun::takeStep` checks only whether the call
succeeded. A test can request a GPU sample and pass even if the sample has the wrong value.

## Scope

In:
- Optional `expect` on a call, with the same paths, comparisons, and verdicts as a record check.
- The same results in `ngen-test` and the editor's Tests pane.

Out:
- Image comparisons, comparisons between steps, and new view methods.
- A special step type for [PBR shading](plan_pbr_shading.md).

**Decision.** Compare the answer directly. A record for the last capture would need shared state and could return another caller's sample.
Direct checks use the answer that belongs to the step.

## Steps

1. In `src/testrunner/testcase.cpp`, share the parser for `expect` and `known` between calls and record checks.
   Use `TestStep::checks` for both. Accept a call without `expect`. Reject an empty or malformed `expect` with its step index.
2. In `src/testrunner/testrun.h` and `testrun.cpp`, generalize `checkRecord` to `checkValues(const TestStep&, const Json&, const std::string& source)`.
   Compare the successful reply once before advancing. Keep the existing record labels and use the step index, method, and path for calls.
3. Keep the existing stop rule for RPC errors. After a value mismatch, continue to the next step so the test can restore its settings.
4. Add parser and execution cases to `src/testrunner/selftest.cpp`. Document the syntax in `src/testrunner/README.md` and `assets/tests/README.md`.

Example for a fixed camera with a dielectric surface at the centre, after the material target lands:

```json
{
    "call": "capture.request",
    "params": {
        "pass": "+",
        "resource": "gbuffer.material",
        "region": {"x": 1280, "y": 720, "width": 1, "height": 1}
    },
    "expect": {
        "error": {"eq": ""},
        "texels[0].value": {"approx": {"value": [0.5, 0, 1, 0.04], "tolerance": 0.00393}}
    }
}
```

`+` selects the last writer. `src/rendertools/capturefiles.cpp:31–38` includes decoded texels for regions of at most 64 pixels.

## Visibility

The existing `tests` record, `tests.result`, `test-run` console command, Tests pane, and results JSON show each comparison.
No new RPC method, record, command, or window is necessary. The view already exposes `capture.request` and `capture`.

## Verification

- `./ngen-cli test --self-test` checks a match, a mismatch, a missing path, invalid syntax, a known mismatch, and a call without checks.
- Before PBR work, check the `prim` reply of `view.pick` in `picking_instances` against the expected path. Keep the independent `status.selected` check.
- Give one call an incorrect expected path. Both hosts must fail that check and show the actual path. The next background pick must still clear selection.
- Restore the correct path. Run the existing suite with validation. No existing verdict changes.

### Results

Both hosts rejected a wrong pick path and still checked the last GPU sample. Both passed all ten checks after correction.
The full CLI suite with validation had 33 passes and the known timeout in `broken_outside_reference`.

The editor selects the editable parent of an instance proxy. The test checks the full path in the pick reply and checks `status.selected`
separately for the rear object and background. The shared runner now creates the screenshot directory because the first editor run lacked it.

## Deferred / follow-ups

- Compare samples from different calls only if fixed reference values cannot express a regression.
