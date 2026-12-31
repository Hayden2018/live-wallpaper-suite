#pragma once

// resource.h
// Non-overlapping pre-reserved RCDATA / ICON resource ID blocks for
// LiveWallpaperSuite.exe so all 7 scenes compile and embed cleanly in parallel
// without editing shared resource headers.
//
// Reserved ID Map:
//   101        : IDI_APP_ICON (Suite multi-res 16/32/48/256px icon)
//   201        : IDR_ASSET_MOON_NASA_JPG (Shared NASA LRO 2K lunar albedo)
//   1000..1099 : moonlit_sea       (define scene IDs inside src/scenes/moonlit_sea/resources.rc & scene header)
//   1100..1199 : koi_pond
//   1200..1299 : solar_system
//   1300..1399 : black_hole
//   1400..1499 : aurora_valley
//   1500..1599 : rainy_window
//   1600..1699 : lakeside_campfire
//   1700..1799 : fireworks

#define IDI_APP_ICON             101
#define IDR_ASSET_MOON_NASA_JPG  201

// Base offsets (each scene owns [BASE .. BASE+99] exclusively!)
#define IDR_BASE_MOONLIT_SEA       1000
#define IDR_BASE_KOI_POND          1100
#define IDR_BASE_SOLAR_SYSTEM      1200
#define IDR_BASE_BLACK_HOLE        1300
#define IDR_BASE_AURORA_VALLEY     1400
#define IDR_BASE_RAINY_WINDOW      1500
#define IDR_BASE_LAKESIDE_CAMPFIRE 1600
#define IDR_BASE_FIREWORKS         1700
