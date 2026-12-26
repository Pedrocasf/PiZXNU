/* PiZXNU: how engine.c and renderer.c know each other. */
#define RENDERER_ID	0x400u			/* only bits 8 to 15 */
/* What libGFXShared makes of it for the first renderer that it finds. */
#define DEVICE_ID	(1u << 24 | 0x20000u | RENDERER_ID)
