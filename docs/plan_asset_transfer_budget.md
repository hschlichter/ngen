# Bound active asset transfers

**Status. Landed.**

## Current state

The kernel killed two asset servers during Sponza loads. The RPC window limits only socket queues.
The server reads every pack and the client allocates the full size on the first chunk. See [ADR 43](adr/0043_packed_data_streamed_over_rpc.md).

## Scope

- In: bound active pack bytes across clients and reserve capacity for small assets.
- Out: packer memory, completed client assets, GPU uploads and texture residency.

## Steps

1. In `src/asset/server/assetserver.h`, separate pending file metadata from active buffers in `Stream`.
2. In `assetserver.cpp`, admit reads on a worker outside the RPC and pack threads. Check size and content hash before the first chunk.
   Return capacity after completion, failure or disconnect. Keep the existing RPC window and interleave active packs.
3. Add a slow reader test with cache replacement and disconnect. Check the editor and server records.

**Decision.** Use a shared byte budget. Smaller chunks alone do not limit the number of partial assets in the client.
Use 256 MiB for large packs and 8 MiB for packs of at most 1 MiB. [ADR 122](adr/0122_limit_transfer_shares_and_retry_changed_packs.md) limits each client to half of each budget.

## Visibility

The `clients` record and the editor's Processes pane show pending, active and peak bytes.
No new RPC or console command is necessary. Existing asset requests drive the stream.

## Verification

A paused reader cannot admit all large packs. A small asset on another connection completes before the reader resumes.
A changed pack cannot arrive under its old hash. A disconnect releases capacity for the next client.
Check the full Sponza texture set with a memory limit and compare the peak with the budget.

The slow reader test passed. A client with a 512 MiB address space received all 96 Sponza textures (8 GiB).
The editor and hosted view ran with limits of 10 GiB of RAM and 6 GiB of swap.
The view reported 407 instances, 96 full textures and three single pixels. The server returned to zero active bytes.

## Deferred / follow-ups

When ngen has a C++ test system, automate the slow reader checks from Verification.
Pause one client and replace a pending pack with different bytes of the same size.
The second client must receive both small and large files before the first resumes.
Check that the original request receives the replacement bytes and that a disconnect releases the budget.

Measure completed texture residency separately if the view still exceeds machine capacity.
