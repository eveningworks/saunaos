// voodoo16_modes.h -- the pixel modes the Voodoo's span is compiled for (voodoo16_raster.c includes
// this twice, VOODOO16_MODE defined each time): a name, then fbzMode, fbzColorPath, alphaMode,
// fogMode and textureMode as a triangle takes them -- fbzMode's low 21 bits, fbzColorPath's 28,
// fogMode's 6, alphaMode's reference byte 0 when the alpha test is off, and textureMode 0 whenever
// the TMU does not run (the colour path reads no texel, or the TMU is off). A triangle in any other
// mode draws through the generic span, the same pixels more slowly.
//
// ADDING A GAME'S MODES: play it, and ~/.local/state/win16/<program>.3dmodes lists those it drew in
// that are not here, most pixels first, each as a line for here (voodoo16_write_missed()); keep those
// with a few percent of the pixels or more. To check one, record the game (`dos16_check run ...
// --record-3d F`): `dos16_check voodoo-replay F`'s hash is the same with --generic and without.

// Carmageddon's race (Voodo2C.exe): the road and cars, bilinear and fogged; the point-sampled ones;
// the translucent ones; the untextured ones.
VOODOO16_MODE(carma_fog_bilinear, 0x94733, 0x0c002429, 0x40400, 0x01, 0x8c26150f)
VOODOO16_MODE(carma_point, 0x94733, 0x0c000039, 0x40400, 0x00, 0x8c261509)
VOODOO16_MODE(carma_blend_point, 0x94733, 0x0c002429, 0x45119, 0x00, 0x8c261509)
VOODOO16_MODE(carma_blend_flat, 0x94731, 0x0400612a, 0x45119, 0x00, 0x00000000)
VOODOO16_MODE(carma_fog_point, 0x94733, 0x0c002429, 0x40400, 0x01, 0x8c261509)
VOODOO16_MODE(carma_fog_flat, 0x94731, 0x0400612a, 0x40400, 0x01, 0x00000000)

// Tomb Raider's 3Dfx build (tomb.exe): the level, bilinear, with and without the depth test; the
// shadow and the menu's translucent ones.
VOODOO16_MODE(tr_nodepth, 0x9433b, 0x0d422429, 0x40400, 0x00, 0x8c2615cf)
VOODOO16_MODE(tr_level, 0x9473b, 0x0d422429, 0x40400, 0x00, 0x8c2615cf)
VOODOO16_MODE(tr_blend_flat, 0xb4379, 0x0542610a, 0x45110, 0x00, 0x00000000)
VOODOO16_MODE(tr_flat, 0x9473b, 0x0542612a, 0x40400, 0x00, 0x00000000)
VOODOO16_MODE(tr_blend_flat_fog, 0xb4379, 0x0542610a, 0x45110, 0x01, 0x00000000)

// Descent II's 3Dfx build (d2_3dfx.exe): the level, bilinear, fogged by its table, blended; the
// point-sampled one beside it.
VOODOO16_MODE(d2_level, 0x84321, 0x0c002425, 0x45110, 0x09, 0x8c261b0f)
VOODOO16_MODE(d2_point, 0x84321, 0x0c000035, 0x45110, 0x09, 0x8c261ecf)

// Screamer 2's 3Dfx build (S2_3DFX.EXE): a race's ground and scenery, bilinear in two texture formats,
// unfogged; the trees and fences, colour-keyed; the ones in one constant colour; the translucent
// ones; the menus' untextured ones.
VOODOO16_MODE(s2_level, 0x84321, 0x0c000035, 0x40400, 0x00, 0x8c261a0f)
VOODOO16_MODE(s2_level_palette, 0x84321, 0x0c000035, 0x40400, 0x00, 0x8c2615cf)
VOODOO16_MODE(s2_keyed, 0x84323, 0x0c000035, 0x40400, 0x00, 0x8c2615cf)
VOODOO16_MODE(s2_constant, 0x84321, 0x0c000036, 0x40400, 0x00, 0x8c261a0f)
VOODOO16_MODE(s2_blend, 0x84321, 0x0c000035, 0x45110, 0x00, 0x8c261ccf)
VOODOO16_MODE(s2_blend_flat, 0x84321, 0x0400003a, 0x45110, 0x00, 0x00000000)

// Shortcut (SHORTCUT.EXE), a demo: its scenes, bilinear, blended and fogged; its glows, added,
// with no depth test.
VOODOO16_MODE(shortcut_scene, 0x9473b, 0x0c482405, 0x45110, 0x01, 0x8ca61a0f)
VOODOO16_MODE(shortcut_glow, 0x943fb, 0x0d422409, 0x44110, 0x01, 0x8ca61a0f)

// Fucktory (FUCKTORY.EXE), a demo: its rooms and things, textured; the translucent untextured ones.
VOODOO16_MODE(fucktory_room, 0x84761, 0x0d422409, 0x40400, 0x00, 0x8c26110f)
VOODOO16_MODE(fucktory_alphamask, 0x94779, 0x0d422409, 0x40400, 0x00, 0x8c26110f)
VOODOO16_MODE(fucktory_lit, 0x84761, 0x0c002429, 0x40400, 0x00, 0x8c26110f)
VOODOO16_MODE(fucktory_blend_flat, 0x84761, 0x0542001a, 0x45110, 0x00, 0x00000000)
VOODOO16_MODE(fucktory_blend_flat_fog, 0x94779, 0x0542001a, 0x45110, 0x00, 0x00000000)

// Trip (TRIP.EXE), a demo: its scenes, bilinear over the untouched texel; the added light; the lit
// ones; the unlit ones, plain and blended; the ones lit by the iterated colour.
VOODOO16_MODE(trip_scene, 0x94739, 0x0d420019, 0x40400, 0x00, 0x8c261a0f)
VOODOO16_MODE(trip_glow, 0x94739, 0x0d420019, 0x44110, 0x00, 0x8c261a0f)
VOODOO16_MODE(trip_lit, 0x94739, 0x0d422409, 0x40400, 0x00, 0x8c261a0f)
VOODOO16_MODE(trip_plain, 0x94739, 0x0d040035, 0x40400, 0x00, 0x8c261a0f)
VOODOO16_MODE(trip_blend, 0x94739, 0x0d040035, 0x1045119, 0x00, 0x8c261b0f)
VOODOO16_MODE(trip_shaded, 0x94739, 0x0d042425, 0x40400, 0x00, 0x8c261a0f)

// Dimension (DIMEN.EXE), a demo: its scenes, bilinear and lit.
VOODOO16_MODE(dimension_scene, 0x84781, 0x0d426c39, 0x00410, 0x00, 0x8c261a0f)

// Redguard's 3Dfx build (RGFX.EXE): the world, bilinear in two texture formats and fogged; the sky,
// the sea and the book, with no depth test; the colour-keyed trees, and the point-sampled labels;
// its movies; the fade over the picture; the subtitles. The labels and the fade unfogged too.
VOODOO16_MODE(rg_world, 0x94739, 0x0d422429, 0x40400, 0x01, 0x8c26150f)
VOODOO16_MODE(rg_world_565, 0x94739, 0x0d422429, 0x40400, 0x01, 0x8c261a0f)
VOODOO16_MODE(rg_nodepth, 0x943f9, 0x0d422429, 0x40400, 0x01, 0x8c26150f)
VOODOO16_MODE(rg_keyed, 0x9473b, 0x0d422429, 0x40400, 0x01, 0x8c26150f)
VOODOO16_MODE(rg_label, 0x943fb, 0x0d422429, 0x40400, 0x01, 0x8c261509)
VOODOO16_MODE(rg_label_clear, 0x943fb, 0x0d422429, 0x40400, 0x00, 0x8c261509)
VOODOO16_MODE(rg_movie, 0x943f9, 0x0d422429, 0x40400, 0x00, 0x8c26150f)
VOODOO16_MODE(rg_fade, 0x943f9, 0x0542610a, 0x45110, 0x01, 0x00000000)
VOODOO16_MODE(rg_fade_clear, 0x943f9, 0x0542610a, 0x45110, 0x00, 0x00000000)
VOODOO16_MODE(rg_text, 0x947f9, 0x0c006136, 0x45110, 0x00, 0x8c26120f)
