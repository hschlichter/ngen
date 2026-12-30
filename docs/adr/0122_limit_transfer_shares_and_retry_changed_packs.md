# 122. Limit each client's share of active transfers and retry changed packs

Date: 2026-12-30

## Status

Accepted

Supersedes [ADR 120](0120_bound_active_asset_transfers_across_clients.md).

## Context

A paused reader could reserve the entire transfer budget. The first pending item could then block other connections.
A repack between the cache check and the file read could also leave a view without the asset until the next edit.

## Decision

The project owner requested these changes during review of PR 33.

- Keep the shared limits of 8 MiB for small packs and 256 MiB for large packs. Limit each connection to half of each budget.
- Select the first eligible item in each queue so another client can pass a paused reader.
- For a pack above 128 MiB, reserve the client's large share. Copy the data to a temporary file.
  Verify the hash before transmission. Read the file in 1 MiB chunks on the transfer thread.
- Publish outputs from `writePackerFile` by rename. On a size or hash mismatch, repeat the cache check under the same request up to three times.

Rejected: a separate full budget per client would make the memory limit grow with the number of connections.
Unlimited retries could keep a request open forever.

## Consequences

One paused client cannot exhaust either budget. Two paused clients can still exhaust a shared budget.
Large individual packs need temporary storage. A failed read after transmission starts ends the transfer instead of mixing versions.

## Verification

- [Transfer plan](../plan_asset_transfer_budget.md) and [asset system](../../src/asset/README.md).
- `src/asset/server/assetserver.cpp`: `transferLoop`, `retryTransfer`, `Outgoing::read` and `pump`.
- A second client received 90 MiB and 1 MiB files while the first client held both queues.
- The first client received the replacement hash and bytes under its original request. A 135 MiB transfer completed, and disconnect released all reservations.
