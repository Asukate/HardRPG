#!/usr/bin/env python3
"""Keep the render targets of deleted framebuffers for the next one of that size.

sceGxmCreateRenderTarget() takes 20-25 ms on the Vita, and vitaGL makes one at
the first draw into every new framebuffer. Canvases that are put away and come
back (the picture behind a menu and the one it is blurred with), and windows of
the same size in scene after scene, paid that each time.

A target is only a size, not tied to any picture memory. The last few that lost
their framebuffer stay, at most vglHrpgKeepTargets of them. One is used again
after the frames the garbage collector would have waited before destroying it,
so the GPU is done with it. When a new target cannot be made, the kept ones are
given back first. Apply after patch_vitagl_texture_ram_preference.py. All of this runs on the thread that owns the GL context.
"""
from __future__ import annotations

import sys
from pathlib import Path

SETUP_END = """    fh_scene_error_log("CreateRenderTarget", result, w, h, *rt);
    if (result) *rt = NULL;
    return result;
}
"""
KEEP = SETUP_END + """
// HardRPG: render targets kept for the next framebuffer of the same size
// (see patch_vitagl_keep_targets.py).
#define VGL_KEPT_KNOWN 64
int vglHrpgKeepTargets = 3;
unsigned vglHrpgTargetsMade = 0, vglHrpgTargetsReused = 0;
static struct {
	SceGxmRenderTarget *rt;
	int w, h;
	uint32_t since; // frame it lost its framebuffer
	GLboolean idle;
} vgl_kept[VGL_KEPT_KNOWN];

static void vgl_drop_idle_targets(void) {
	for (int i = 0; i < VGL_KEPT_KNOWN; i++) {
		if (vgl_kept[i].rt && vgl_kept[i].idle && vgl_framecount - vgl_kept[i].since >= FRAME_PURGE_FREQ) {
			sceGxmDestroyRenderTarget(vgl_kept[i].rt);
			vgl_kept[i].rt = NULL;
		}
	}
}

static int vgl_get_fbo_target(SceGxmRenderTarget **rt, int w, int h) {
	int unused = -1;
	for (int i = 0; i < VGL_KEPT_KNOWN; i++) {
		if (!vgl_kept[i].rt) {
			unused = i;
		} else if (vgl_kept[i].idle && vgl_kept[i].w == w && vgl_kept[i].h == h && vgl_framecount - vgl_kept[i].since >= FRAME_PURGE_FREQ) {
			vgl_kept[i].idle = GL_FALSE;
			*rt = vgl_kept[i].rt;
			vglHrpgTargetsReused++;
			return 0;
		}
	}
	int r = setup_render_target(rt, w, h, MAX_SCENES_PER_FRAME);
	if (r) {
		vgl_drop_idle_targets();
		r = setup_render_target(rt, w, h, MAX_SCENES_PER_FRAME);
	}
	if (r)
		return r;
	vglHrpgTargetsMade++;
	if (unused >= 0) {
		vgl_kept[unused].rt = *rt;
		vgl_kept[unused].w = w;
		vgl_kept[unused].h = h;
		vgl_kept[unused].idle = GL_FALSE;
	}
	return 0;
}

// A framebuffer is done with its target.
void vgl_release_fbo_target(SceGxmRenderTarget *rt) {
	int me = -1, oldest = -1, idle = 0;
	for (int i = 0; i < VGL_KEPT_KNOWN; i++) {
		if (vgl_kept[i].rt == rt)
			me = i;
		else if (vgl_kept[i].rt && vgl_kept[i].idle) {
			idle++;
			if (oldest < 0 || (int32_t)(vgl_kept[i].since - vgl_kept[oldest].since) < 0)
				oldest = i;
		}
	}
	if (me >= 0 && vglHrpgKeepTargets > 0) {
		vgl_kept[me].idle = GL_TRUE;
		vgl_kept[me].since = vgl_framecount;
		if (idle < vglHrpgKeepTargets)
			return;
		me = oldest;
		rt = vgl_kept[me].rt;
	}
	if (me >= 0)
		vgl_kept[me].rt = NULL;
	mark_rt_as_dirty(rt);
}
"""
OLD_MAKE = ("int r = setup_render_target(&active_write_fb->target, active_write_fb->width, "
            "active_write_fb->height, MAX_SCENES_PER_FRAME);")
NEW_MAKE = "int r = vgl_get_fbo_target(&active_write_fb->target, active_write_fb->width, active_write_fb->height);"
DECL_AT = "GLboolean vgl_shared_hidden_depth(uint32_t w, uint32_t h, SceGxmDepthStencilSurface *surface);"
DECL = "void vgl_release_fbo_target(SceGxmRenderTarget *rt); // HardRPG: kept render targets\n" + DECL_AT
API_AT = "void vglHrpgTexturesPreferRam(GLboolean prefer);"
API = API_AT + """

// HardRPG: render targets of deleted framebuffers kept for the next one of the
// same size (0 = none), and how many were made and used again.
extern int vglHrpgKeepTargets;
extern unsigned vglHrpgTargetsMade, vglHrpgTargetsReused;"""
OLD_FREE, NEW_FREE = "mark_rt_as_dirty(fb->target)", "vgl_release_fbo_target(fb->target)"


def patch(path: Path, pairs) -> None:
    text = path.read_text()
    for old, new, count in pairs:
        if new in text:
            continue
        if text.count(old) != count:
            raise SystemExit(f"{path}: expected {count} of {old[:60]!r}, found {text.count(old)}")
        text = text.replace(old, new)
    path.write_text(text)


def main() -> None:
    src = Path(sys.argv[1])
    patch(src / "shared.h", [(DECL_AT, DECL, 1)])
    patch(src / "vitaGL.h", [(API_AT, API, 1)])
    patch(src / "gxm.c", [(SETUP_END, KEEP, 1), (OLD_MAKE, NEW_MAKE, 1)])
    patch(src / "framebuffers.c", [(OLD_FREE, NEW_FREE, 5)])
    patch(src / "textures.c", [(OLD_FREE, NEW_FREE, 1)])
    print("vitaGL: render targets kept for reuse")


if __name__ == "__main__":
    main()
