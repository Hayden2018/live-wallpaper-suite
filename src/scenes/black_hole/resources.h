#pragma once

// scenes/black_hole/resources.h
// Pre-reserved resource ID block 1300..1399 for Black Hole (v4).
// NOTE: Windows rc.exe requires plain integer literals (no parenthesized arithmetic!).

#define IDR_BH_HLSL_COMMON       1301
#define IDR_BH_HLSL_BLACKHOLE    1302
#define IDR_BH_HLSL_POST         1303

#define IDR_BH_CSO_VS_BLACKHOLE  1321
#define IDR_BH_CSO_PS_BLACKHOLE  1322
#define IDR_BH_CSO_VS_POST       1323
#define IDR_BH_CSO_PS_BRIGHTPASS 1324
#define IDR_BH_CSO_PS_DOWNSAMPLE 1325
#define IDR_BH_CSO_PS_BLUR       1326
#define IDR_BH_CSO_PS_COMPOSITE  1327
#define IDR_BH_CSO_PS_BAKE       1328
#define IDR_BH_CSO_PS_DYNAMIC    1329
