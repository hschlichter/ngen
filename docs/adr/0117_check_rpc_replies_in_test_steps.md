# 117. Test steps check RPC replies with the same comparisons as records

Date: 2026-12-29

## Status

Accepted

## Context

[ADR 115](0115_tests_are_expect_json_run_through_a_view_s_methods_and_records.md) checks record values, but some values belong to one call.
A GPU capture returns texels to its caller. The editor can change a pick selection to an editable parent before a record shows it.

## Decision

For the PBR test work on 2026-12-29, extend the shared runner rather than either host.

- A call can include `expect`. Compare its successful reply before the next step with the existing path, comparison, and `known` rules.
- Include the step index, method, and path in the result. Keep record labels unchanged.
- Continue after a mismatch so the test can restore settings. Stop after an RPC error because later steps can depend on that call.

Rejected: a shared record for the last capture can return another caller's sample. A special pixel step would duplicate the comparison code.

## Consequences

Both hosts can check GPU values without image comparisons or test code in the view. Tests must choose stable sample positions and tolerances.
The runner does not compare replies from different calls.

## Verification

- [Plan](../plan_test_call_results.md). `parseStep` in `src/testrunner/testcase.cpp` and `TestRun::takeStep` and `checkValues` in `src/testrunner/testrun.cpp`.
- `src/testrunner/selftest.cpp` checks invalid syntax, mismatches, missing paths, and known and fixed results.
- Both hosts rejected a wrong `view.pick` result in `picking_instances` and still checked the background texel. Both passed after correction.
- Difference from the plan: `checkValues` also takes the source label. Only the rear object and background use independent selection checks because
  the editor selects the editable parent of an instance proxy.
