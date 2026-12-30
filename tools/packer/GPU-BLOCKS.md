# Marked GPU blocks in packed MV/MZ games

The Vita's graphics chip draws BC1/BC3 (DXT1/DXT5) blocks directly. HardRPG 0.8 hands a **marked** picture over as it is
stored: a quarter (BC1) or half (BC3) of the graphics memory of a 16-bit texture, and nothing to decode. Without the mark
the same file still becomes a 16-bit texture, so older packed games do not change, and older readers ignore the mark.

## File
Header of 28 bytes, little endian (`backends/mvmz/runtime/src/hpic.h`), then one zstd stream:

| Byte | Meaning |
|---|---|
| 0-3 | `HPIC` |
| 4 | version 1 |
| 5 | format: 4 = BC1 (no transparency), 5 = BC3 (colours multiplied by alpha) |
| 6 | **marks: bit 0 = "the game only draws this picture"**; other bits 0 |
| 7 | 0 |
| 8-23 | width, height as the game sees them; width, height as stored (smaller for pictures kept at the Vita's size) |
| 24-27 | size of the blocks before zstd |

The blocks lie in rows from the top left, `ceil(stored width / 4)` a row, as in a DDS file. zstd level 19, window log at most 18.
Only the picture data is marked; an encrypted game's 16-byte header goes around it as before.
BC1 blocks must have colour 0 > colour 1, or no texel of the fourth colour (it would be see-through black on the chip).

## Pieces
A picture is stored **whole**. The runtime cuts it at load time into tiles of 512 x 512 stored pixels by copying blocks, leaves
out empty edges, and puts each tile in the chip's own order (Morton order; sides are powers of two). Nothing about tiles is
in the file, so their size can change without packing again.

## Which pictures
`drawn` in `hrpack.py` and `web/rules.js`, both the same: in `img/` of an MV/MZ game, no folder in the path containing
`characters`, `system`, `face`, `icon` or `windowskins`, and not one that must stay lossless (`plain`: titles and so on).

`hp_picture` (`encode.cpp`) then takes marked blocks when
- the stored picture has at least 262,144 pixels (the runtime ignores the mark below that),
- it has more than 64 colours (masks and region maps stay exact),
- PSNR is at least 33 dB, at most 9 % of the fine detail is lost and at most 43 % in the worst tenth, and whole areas are
  at most 0.6 levels off in colour (14 pictures judged on a Vita, all fine),
- the file is smaller than the original.

They win over a smaller lossless or lossy form then: graphics memory counts more than a few KB on the card.
Modes: `balanced`, `small`, and `fast`. `lossless` and `same` never mark.

Interface: `HpOptions` has one more field at the end, `int32 drawn` (byte 28; `codec.js` writes it too).

## In the runtime
On by default. Off: `ux0:/data/runtime_no_gpu_blocks.flag`. Whatever needs pixels (getPixel, getImageData, hue, drawing into the
picture, repeating fills, 3D matrix) makes the ordinary texture from the file, as before.
