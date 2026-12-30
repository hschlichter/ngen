# 120. Bound active asset transfers across clients

Date: 2026-12-30

## Status

Superseded by [ADR 122](0122_limit_transfer_shares_and_retry_changed_packs.md)

## Context

The kernel killed two asset servers while the editor loaded Sponza.
The 8 MiB RPC window in [ADR 43](0043_packed_data_streamed_over_rpc.md) excludes the complete files that wait for transmission.
The view also allocates the full size of each pack on the first chunk.

## Decision

Queue file metadata until a shared byte budget admits a read. Alternate between small and large packs.
Reserve 8 MiB for packs up to 1 MiB and 256 MiB for larger packs. Let one oversized pack use the large queue alone.

Read on a separate thread. Check the content hash before transmission and keep the bytes stable until the last chunk enters the RPC queue.

## Consequences

The budget limits concurrent partial packs without changes to the protocol.
A pending request can fail if a new pack replaces its file. The hash check costs one pass over the bytes.
The budget does not limit the memory for completed textures or GPU uploads.

## Verification

- [Transfer plan](../plan_asset_transfer_budget.md) and [asset system](../../src/asset/README.md).
- `src/asset/server/assetserver.cpp`: `deliver`, `transferLoop`, `pump` and the disconnect handler.
- A one-time test covered a slow reader, a small request, a replacement of the same size and a disconnect.
- The hosted view showed 407 instances and 96 textures of 4096 × 4096 pixels. The hosted view used at most 178957024 active transfer bytes in the final run.
