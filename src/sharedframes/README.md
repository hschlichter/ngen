# Shared frames

`sharedframes` carries frames of pixels from one process to another through memory both map. A hosted ngen-view writes its frames
(`src/view/README.md`, "A hosted view"); the editor's 3D View pane reads the newest and shows it (`src/editor/README.md`, "The 3D View"). It
knows nothing of Vulkan, SDL, RPC or either program: a writer, a reader, and the memory between them.

## Rules

- **Neither side waits for the other to move a frame.** The slots go round as a triple buffer, so the writer always has a slot to fill and
  the reader always has the newest whole frame.
- **A frame is whole when the reader sees it.** The writer writes the pixels and the frame's info before the swap that hands the slot over.
- **Nothing outlives the two processes.** The memory is a memfd, not a file in `/dev/shm`: when both have closed it, it's gone.
- **The pixels are what the renderer wrote.** BGRA, 8 bits a channel, sRGB-encoded, top row first, `width * 4` bytes a row: the layout of
  the view's `B8G8R8A8_SRGB` images and of SDL's `ARGB8888` textures, so neither side converts.

## The memory

The reader makes it (`Memory::create`), for frames up to the largest size either side will use. The writer gets the fd when it starts (the
editor passes it as fd 3, `ChildProcess::Options::passFd`) and maps it (`Memory::open`), checking its magic and version. The memfd is
`MFD_CLOEXEC`, so no other child inherits it.

| Part | What |
|---|---|
| `Header` | the magic, the version, the largest size, the slot size and where the pixels start, the pid of the process that made it (`readerPid`, the editor); one `FrameInfo` per slot; the atomics both sides change (the wanted size and the display's rate the reader's, `middle` both's, `published` the writer's, `taken` the reader's) |
| slots 0, 1, 2 | `maxWidth * maxHeight * 4` bytes each, rounded up to a page |

The memfd's pages are allocated only as frames are written, so frames sized for a 4K display cost what the frames rendered fill. A
`FrameInfo` says what the frame is besides its pixels: its seq (frames published so far), the writer's frame number, its size, the camera, the
last input it took, the mouse cursor the writer's ImGui asks for and whether it wants typed text.

## One frame

Each side holds one slot; the third is in the middle (`Header::middle`, with a bit that says it holds a frame the reader hasn't taken).

1. The reader writes the size it shows frames at (`Reader::setWanted`); the writer reads it (`Writer::wanted`), within the largest size.
   Width and height are one 64-bit atomic (`Header::wantedSize`), so the writer never pairs a new width with an old height.
2. The writer fills the slot it holds (`Writer::pixels`), then publishes it (`Writer::publish`): the slot's info is written, the slot swapped
   with the middle one, marked fresh, and `published` counts it. The writer holds the slot that was in the middle.
3. The reader takes the frame when the middle one is fresh (`Reader::take`): it swaps the middle slot for its own and stores the frame's seq
   in `taken`. Until a fresher frame comes, `Reader::current` gives the one it holds. A frame whose size doesn't fit (none, larger than the
   largest size, more pixels than a slot holds) is taken and refused, and counted (`Reader::refused`): the writer is another process.

The writer never waits for the reader: it publishes at its own rate, overwriting a frame in the middle the reader never took, and the reader
sees only whole frames. `taken` says which the reader took last, for the records. The reader also writes the refresh rate of the display it
shows the frames on (`Reader::setDisplayRate`, `Header::displayMilliHz`, 0 for none known), which a writer may pace itself by
(`Writer::displayRate`; ngen-view does with `view.vsync` on).

## Files

| File | What |
|---|---|
| `sharedframes.*` | `FrameInfo`, `Header`, `Memory`, `Writer`, `Reader` |
