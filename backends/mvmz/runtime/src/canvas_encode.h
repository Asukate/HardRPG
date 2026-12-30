// canvas.toDataURL(): straight RGBA pixels to a PNG or JPEG data URL. Save
// screens that keep a small picture of the game need it: without it the save
// itself fails (#125; sai_Scenefile, YKNR_SaveThumbnail, KNSMZ_Save ...).
#pragma once
#include <cstdint>
#include <string>

namespace canvas_encode {
// type: "image/jpeg" gives a JPEG, anything else a PNG, as browsers do for
// kinds they cannot write. quality: 0..1, any other value means the usual 0.92.
// JPEG has no transparency: it is laid over black (rgba is changed for that).
// Empty string when there is no memory for it.
std::string toDataUrl(uint8_t *rgba, int w, int h, const std::string &type, double quality);
std::string base64(const uint8_t *data, size_t size);
}
