#pragma once
#include <Arduino.h>
#include <math.h>
#include "MarauderAssets.h"

// ============================================================================
// 哈利波特「活点地图 (Marauder's Map)」视觉引擎与动态魔法脚印系统
// 设计灵感与核心机制对齐 docs/The-Marauders-Map：
// 1. 真实羊皮纸照片纹理 (128x128 无缝平铺) + 正片叠底 (multiply) 融合地图墨水
// 2. 4 帧踩踏展开脚印动画 (脚跟->脚掌) + multiply 渗纸 + 云雾消散 + 静止保留末两枚脚印
// 3. 进入主题时从空白羊皮纸如魔雾散开般显现 (900ms)
// 4. 夜间「魔杖发光 (Lumos)」径向照明：照亮地图中心，边缘平滑沉入暗褐
// ============================================================================

namespace MarauderMap {

// ---- 调色板常量 (RGB565) ----
// 视觉方向：干净暖米黄羊皮纸 + 焦茶棕黑钢笔墨线 + 暗金黄铜 + 酒红蜡封（避免冷灰/发泥）
static constexpr uint16_t C_PARCHMENT   = 0xE6D3; // #E8DAB8 干净暖羊皮纸中调
static constexpr uint16_t C_PARCH_LIGHT = 0xF736; // #F5E8C8 亮象牙羊皮纸
static constexpr uint16_t C_SHADOW      = 0xB46A; // #B28C56 暖焦茶旧纸边
static constexpr uint16_t C_INK_DARK    = 0x28E1; // #2C1C0E 深邃焦棕黑钢笔墨水
static constexpr uint16_t C_INK_MID     = 0x5A03; // #5C401E 古典褐墨水
static constexpr uint16_t C_INK_LIGHT   = 0xB50B; // #B2A05E 浅褐陈旧墨痕
static constexpr uint16_t C_ACCENT      = 0x8164; // #822C22 浓郁酒红蜡封/导航路线
static constexpr uint16_t C_GOLD        = 0xCC86; // #CC9034 暖黄铜暗金魔法强调
static constexpr uint16_t C_WATER_BASE  = 0xC58D; // 水浸染湿羊皮纸茶褐底色
static constexpr uint16_t C_PARK_BASE   = 0xE671; // 纯暖麦黄纸色（无绿）
static constexpr uint16_t C_ROAD_FILL   = 0xF757; // 矢量回退亮象牙羊皮纸路芯
static constexpr uint16_t C_BLDG_FILL   = 0xDEC0; // 建筑平面图基准（较空地沉一档）
static constexpr uint16_t C_HALO_DAY    = 0xF757; // 日间文字暖象牙描边

// ---- 夜间「魔杖发光」专属配色 ----
static constexpr uint16_t C_NIGHT_CENTER = 0xC56C; // 魔杖照明中心暖羊皮纸基准
static constexpr uint16_t C_NIGHT_EDGE   = 0x1040; // 魔杖光圈外缘深邃暗褐
static constexpr uint16_t C_NIGHT_HALO   = 0x20A1; // 夜间文字深褐描边
static constexpr uint16_t C_NIGHT_TEXT   = 0xF6F3; // 夜间羊皮纸暖亮字
static constexpr uint16_t C_NIGHT_ACCENT = 0xB9E4; // 夜间提亮酒红路线
static constexpr uint16_t C_NIGHT_GLOW   = 0xF6D1; // 魔杖中心暖烛微光

// ---- 1. 真实羊皮纸内部 SRAM 纹理 (64x64 = 8KB) + 脚印 SRAM (1.15KB) + 径向光照查表 ----
// 驻留内部高速 SRAM，彻底消除每帧 17 万像素的 PSRAM/Flash 随机读 Cache 抖动！
static uint16_t paperSram[64 * 64];
static uint8_t cloudSram[64 * 64];
static uint8_t footSram[2][4][24][6];
static uint8_t wandLightLut[256];          // 夜间魔杖径向衰减系数 (0..255)
static uint8_t dayVignetteLut[256];        // 日间边缘旧纸阴影系数 (0..255)
static bool texReady = false;

static inline uint32_t hash2d(int x, int y) {
  uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

static void init() {
  if (texReady) return;
  // 从 128x128 羊皮纸素材做 2x2 均值降采样到 64x64 高速 SRAM，
  // 同时重映射为更干净、温暖的米黄羊皮纸色域，并叠加细腻纸纤维与轻微折痕质感
  for (int y = 0; y < 64; y++) {
    int sy = y << 1;
    // 淡淡的十字折痕阴影（模拟折叠过的古老羊皮纸）
    int creaseY = abs(y - 32);
    float creaseF = (creaseY <= 2) ? (0.94f + creaseY * 0.025f) : 1.0f;
    for (int x = 0; x < 64; x++) {
      int sx = x << 1;
      int rSum = 0, gSum = 0, bSum = 0;
      for (int dy = 0; dy < 2; dy++) {
        for (int dx = 0; dx < 2; dx++) {
          uint8_t idx = pgm_read_byte(&MARAUDER_PARCHMENT_IDX[((sy + dy) << 7) | (sx + dx)]);
          uint16_t c = pgm_read_word(&MARAUDER_PARCHMENT_PAL[idx]);
          rSum += ((c >> 11) & 31);
          gSum += ((c >> 5) & 63);
          bSum += (c & 31);
        }
      }
      // 还原为 0..255 亮度参考
      float lum = ((rSum * 8.22f + gSum * 4.05f + bSum * 8.22f) * 0.25f) / 3.0f;
      // 拉开并归一化纹理起伏到 [-1, +1]
      float n = (lum - 178.0f) * 0.022f;
      if (n < -1.0f) n = -1.0f;
      if (n > 1.0f)  n = 1.0f;

      // 细腻横向纸纤维微扰
      float fiber = ((int)(hash2d(x, y >> 1) & 31) - 15) * 0.0045f;
      int creaseX = abs(x - 32);
      float cf = creaseF * ((creaseX <= 2) ? (0.95f + creaseX * 0.02f) : 1.0f);

      // 暖米黄象牙羊皮纸基准 #ECDDB8 -> (236, 221, 184)
      float tone = (1.0f + n * 0.075f + fiber) * cf;
      int rr = (int)lroundf(238.0f * tone);
      int gg = (int)lroundf(222.0f * tone);
      int bb = (int)lroundf(182.0f * tone);
      if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
      if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
      if (bb < 0) bb = 0; else if (bb > 255) bb = 255;

      paperSram[(y << 6) | x] = (uint16_t)(((rr >> 3) << 11) | ((gg >> 2) << 5) | (bb >> 3));
      cloudSram[(y << 6) | x] = pgm_read_byte(&MARAUDER_CLOUD_TEX[(y << 6) | x]);
    }
  }
  // 拷贝 4 帧脚印掩模到 SRAM
  for (int lr = 0; lr < 2; lr++) {
    for (int fr = 0; fr < 4; fr++) {
      for (int r = 0; r < 24; r++) {
        for (int c = 0; c < 6; c++) {
          footSram[lr][fr][r][c] = pgm_read_byte(&MARAUDER_FOOT_FRAMES[lr][fr][r][c]);
        }
      }
    }
  }

  for (int i = 0; i < 256; i++) {
    float r = sqrtf((float)(i << 8));
    // 夜间魔杖发光：中心 72px 内明亮(255)，72..228px 平滑三次方衰减至 32
    if (r <= 72.0f) {
      wandLightLut[i] = 255;
    } else if (r >= 228.0f) {
      wandLightLut[i] = 32;
    } else {
      float t = (r - 72.0f) / (228.0f - 72.0f);
      float s = t * t * (3.0f - 2.0f * t);
      wandLightLut[i] = (uint8_t)lroundf(255.0f - s * (255.0f - 32.0f));
    }

    // 日间旧纸焦边：172px 内保持 100% 干净米黄纸色(255)，172..233px 平滑过渡至暖焦茶旧边(184)
    if (r <= 172.0f) {
      dayVignetteLut[i] = 255;
    } else if (r >= 233.0f) {
      dayVignetteLut[i] = 184;
    } else {
      float t = (r - 172.0f) / (233.0f - 172.0f);
      dayVignetteLut[i] = (uint8_t)lroundf(255.0f - t * t * (255.0f - 184.0f));
    }
  }
  texReady = true;
}

// 查取真实无缝羊皮纸像素（内部 SRAM 零延迟读取）
static inline uint16_t samplePaper(int32_t wu, int32_t wv) {
  return paperSram[(((wv >> 1) & 63) << 6) | ((wu >> 1) & 63)];
}

// 查取云雾值 (0..255，内部 SRAM 零延迟读取)
static inline uint8_t sampleCloud(int32_t wu, int32_t wv) {
  return cloudSram[((wv & 63) << 6) | (wu & 63)];
}

// 核心正片叠底 (multiply)：将真实羊皮纸 RGB565 与灰度系数 g (0..256) 相乘
// g=256 保持 100% 原始羊皮纸亮色；g=130 呈现浓郁的焦茶褐渗墨线
static inline uint16_t multiply565(uint16_t paper, uint32_t g) {
  if (g >= 255u) return paper;
  uint32_t r  = (((paper >> 11) & 31u) * g) >> 8;
  uint32_t gr = (((paper >> 5) & 63u) * g) >> 8;
  uint32_t b  = ((paper & 31u) * g) >> 8;
  return (uint16_t)((r << 11) | (gr << 5) | b);
}

// 快速 RGB565 安全混合 (t: 0..255, 0=a, 255=b) —— 无减法下溢串色
static inline uint16_t mix565(uint16_t a, uint16_t b, uint32_t t) {
  if (t == 0) return a;
  if (t >= 255) return b;
  uint32_t t5 = (t + 4) >> 3;
  uint32_t sa = ((uint32_t)a | ((uint32_t)a << 16)) & 0x07E0F81Fu;
  uint32_t sb = ((uint32_t)b | ((uint32_t)b << 16)) & 0x07E0F81Fu;
  uint32_t m  = ((sa * (32u - t5) + sb * t5) >> 5) & 0x07E0F81Fu;
  return (uint16_t)(m | (m >> 16));
}

// 单像素夜间魔杖光罩 / 日间旧纸压暗
static inline uint16_t applyLightAtPixel(uint16_t col, int px, int py, int lightCx, int lightCy, bool night, uint8_t breath) {
  int dx = px - lightCx, dy = py - lightCy;
  int idx = (dx * dx + dy * dy) >> 8;
  if (!night) {
    // 日间模式屏幕中心 r < 165px (idx < 106) 零查表直接返回
    if (idx < 106) return col;
    if (idx > 255) idx = 255;
    uint8_t k = dayVignetteLut[idx];
    return (k >= 254) ? col : mix565(C_SHADOW, col, k);
  }
  if (idx > 255) idx = 255;
  int k = (int)wandLightLut[idx];
  if (idx < 12) {
    int glow = ((12 - idx) * breath) >> 4;
    col = mix565(col, C_NIGHT_GLOW, (uint32_t)glow);
  }
  return mix565(C_NIGHT_EDGE, col, (uint32_t)k);
}

// ---- 2. 云雾魔法显现转场 & 墨水路线显现状态 ----
static unsigned long themeEnterAt = 0;
static bool pendingReveal = false;
static unsigned long routeRevealAt = 0;
static constexpr uint32_t THEME_OPEN_MS   = 1500;
static constexpr uint32_t ROUTE_REVEAL_MS = 1400;

static inline void onEnterTheme(uint32_t nowMs) {
  (void)nowMs;
  pendingReveal = true;
  themeEnterAt = 0;
}

static inline void beginRevealIfPending(uint32_t nowMs) {
  if (pendingReveal) {
    pendingReveal = false;
    themeEnterAt = nowMs ? nowMs : 1;
  }
}

static inline void triggerRouteReveal(uint32_t nowMs) {
  routeRevealAt = nowMs;
}

static inline float routeRevealFrac(uint32_t nowMs) {
  if (!routeRevealAt) return 1.0f;
  uint32_t el = nowMs - routeRevealAt;
  if (el >= ROUTE_REVEAL_MS) return 1.0f;
  float t = (float)el / (float)ROUTE_REVEAL_MS;
  return 1.0f - (1.0f - t) * (1.0f - t);
}

// ---- 3. 4 帧踩踏脚印引擎 + 云雾消散 + 静止保留最后两枚 ----
static constexpr int MAX_PRINTS = 20;
static constexpr uint32_t PRINT_FRAME_MS = 55;   // 保持快速利落的 4 帧踩踏展开 (0..220ms)
static constexpr uint32_t PRINT_HOLD_MS  = 3200; // 保留足够时间形成多枚脚印拖尾
static constexpr uint32_t PRINT_LIFE_MS  = 7500; // 缓慢云雾消散，呈现清晰的渐隐尾迹

struct Footprint {
  float wx, wy;
  float hdgRad;
  uint32_t birthMs;
  uint8_t isLeft;
  bool pinned;  // 静止时保留最后两枚脚印 (.footprint.last)
  bool active;
};

static Footprint prints[MAX_PRINTS];
static int printHead = 0;
static bool fpInited = false;
static int fpLastFrame = -1;
static float fpLastX = 0.0f, fpLastY = 0.0f;
static float fpAccumDist = 0.0f;
static float fpSmoothedHdg = 0.0f;
static uint8_t fpNextLeft = 1;
static uint32_t lastMoveMs = 0;

static inline void resetFootprints() {
  for (int i = 0; i < MAX_PRINTS; i++) {
    prints[i].active = false;
    prints[i].pinned = false;
  }
  fpAccumDist = 0.0f;
  fpInited = false;
  lastMoveMs = 0;
}

static inline float wrapRad(float a) {
  while (a > (float)M_PI) a -= 2.0f * (float)M_PI;
  while (a < -(float)M_PI) a += 2.0f * (float)M_PI;
  return a;
}

static void updateFootprints(float cx, float cy, float viewHdgDeg, float posKmh,
                             float sc, int posFrame, bool gpsWeak,
                             uint32_t nowMs, uint32_t posAt) {
  // 清理非 pinned 的过期脚印
  for (int i = 0; i < MAX_PRINTS; i++) {
    if (prints[i].active && !prints[i].pinned && (nowMs - prints[i].birthMs) >= PRINT_LIFE_MS) {
      prints[i].active = false;
    }
  }

  if (posAt == 0) return;

  if (!fpInited || posFrame != fpLastFrame) {
    if (posFrame != fpLastFrame) resetFootprints();
    fpLastFrame = posFrame;
    fpLastX = cx;
    fpLastY = cy;
    fpSmoothedHdg = viewHdgDeg * (float)M_PI / 180.0f;
    fpAccumDist = 0.0f;
    fpInited = true;
    return;
  }

  float dx = cx - fpLastX;
  float dy = cy - fpLastY;
  float step = sqrtf(dx * dx + dy * dy);
  fpLastX = cx;
  fpLastY = cy;

  if (step > 150.0f) {
    resetFootprints();
    fpLastFrame = posFrame;
    fpLastX = cx;
    fpLastY = cy;
    fpSmoothedHdg = viewHdgDeg * (float)M_PI / 180.0f;
    fpInited = true;
    return;
  }

  bool stationary = (posKmh < 1.5f || (nowMs - posAt) > 3000);
  if (stationary) {
    // 静止时保留最近落下的 2 枚脚印（复刻 .footprint.last），其余正常淡出
    if (lastMoveMs && (nowMs - lastMoveMs) >= 600) {
      for (int k = 1; k <= 2; k++) {
        int idx = (printHead - k + MAX_PRINTS) % MAX_PRINTS;
        if (prints[idx].active) prints[idx].pinned = true;
      }
    }
    return;
  }

  // 重新开始移动：解除之前 pinned 的脚印，刷新它们的 birthMs 让其自然淡出
  for (int i = 0; i < MAX_PRINTS; i++) {
    if (prints[i].active && prints[i].pinned) {
      prints[i].pinned = false;
      prints[i].birthMs = (nowMs > PRINT_HOLD_MS) ? (nowMs - PRINT_HOLD_MS) : 0;
    }
  }
  if (step > 0.05f) lastMoveMs = nowMs;

  float effSc = sc < 0.12f ? 0.12f : sc;
  float strideM = 18.0f / effSc; // 保持清晰不重叠的步距
  if (posKmh > 35.0f) strideM *= 1.15f;
  if (strideM < 1.8f) strideM = 1.8f;
  if (strideM > 38.0f) strideM = 38.0f;

  fpAccumDist += step;
  if (fpAccumDist < strideM) return;

  float targetHdg = viewHdgDeg * (float)M_PI / 180.0f;
  float gain = gpsWeak ? 0.22f : 0.48f;
  if (step > 0.25f) {
    float moveHdg = atan2f(dx, dy);
    float diff = wrapRad(moveHdg - fpSmoothedHdg);
    fpSmoothedHdg = wrapRad(fpSmoothedHdg + diff * gain);
  } else {
    float diff = wrapRad(targetHdg - fpSmoothedHdg);
    fpSmoothedHdg = wrapRad(fpSmoothedHdg + diff * (gain * 0.5f));
  }

  int spawned = 0;
  float latDistM = 4.6f / effSc; // 左右脚保持舒适间距
  if (latDistM < 0.6f) latDistM = 0.6f;
  if (latDistM > 9.0f) latDistM = 9.0f;

  while (fpAccumDist >= strideM && spawned < 2) {
    fpAccumDist -= strideM;
    float side = fpNextLeft ? -latDistM : latDistM;
    float fx = cx + cosf(fpSmoothedHdg) * side;
    float fy = cy - sinf(fpSmoothedHdg) * side;

    Footprint &fp = prints[printHead];
    fp.wx = fx;
    fp.wy = fy;
    fp.hdgRad = fpSmoothedHdg;
    fp.birthMs = nowMs;
    fp.isLeft = fpNextLeft;
    fp.pinned = false;
    fp.active = true;

    printHead = (printHead + 1) % MAX_PRINTS;
    fpNextLeft ^= 1;
    spawned++;
  }
  if (fpAccumDist >= strideM) fpAccumDist = fmodf(fpAccumDist, strideM);
}

static inline bool hasActiveFootprints() {
  for (int i = 0; i < MAX_PRINTS; i++) {
    if (prints[i].active && !prints[i].pinned) return true;
  }
  return false;
}

// 读取 12x24 脚印帧某像素的 4-bit Alpha (内部 SRAM 零 Flash 读取)
static inline uint8_t readFootMask(int lr, int frameIdx, int ix, int iy) {
  uint8_t b = footSram[lr][frameIdx][iy][ix >> 1];
  return (ix & 1) ? (b & 0x0F) : (b >> 4);
}

// 辅助：统一的 2D/3D 俯仰透视参数与局部坐标投影（与 PlayerSprites.h 曲线一致）
static inline float marauderScaleY(float pitchDeg) {
  if (pitchDeg >= 88.5f) return 1.0f;
  float p = constrain(pitchDeg, 20.0f, 88.5f);
  return 0.45f + 0.55f * sinf(p * 0.0174532925f);
}

static inline void projectPitchPt(float cx, float cy, float lx, float ly, float pitchDeg,
                                  float &ox, float &oy, float &persp) {
  if (pitchDeg >= 88.5f) {
    ox = cx + lx;
    oy = cy + ly;
    persp = 1.0f;
    return;
  }
  float p = constrain(pitchDeg, 20.0f, 88.5f);
  float tiltT = (90.0f - p) / 70.0f;
  float scaleY = 0.45f + 0.55f * sinf(p * 0.0174532925f);
  persp = constrain(1.0f + (ly / 28.0f) * 0.30f * tiltT, 0.65f, 1.35f);
  ox = cx + lx * persp;
  oy = cy + ly * scaleY * (1.0f + (ly / 60.0f) * 0.12f * tiltT);
}

// 将单个旋转脚印以 multiply 渗纸融合（支持 4 帧踩踏 + 云雾消散 + 3D 俯仰压扁 + Q16 定点增量）
static void stampFootprintFb(uint16_t *fb, int W, int H, float sx, float sy,
                             float relAngleRad, bool isLeft, int frameIdx,
                             uint8_t opacity255, uint8_t cloudFade, float scalePx,
                             bool night, int lightCx, int lightCy, float pitchDeg = 90.0f) {
  if (opacity255 < 6 || scalePx < 0.35f) return;
  if (frameIdx < 0) frameIdx = 0; else if (frameIdx > 3) frameIdx = 3;

  float ySquash = marauderScaleY(pitchDeg);
  float halfW = 6.0f * scalePx;
  float halfH = 12.0f * scalePx;
  int radX = (int)ceilf(sqrtf(halfW * halfW + halfH * halfH)) + 1;
  int radY = (int)ceilf(radX * ySquash) + 2;
  int x0 = (int)floorf(sx) - radX, x1 = (int)ceilf(sx) + radX;
  int y0 = (int)floorf(sy) - radY, y1 = (int)ceilf(sy) + radY;
  if (x1 < 0 || x0 >= W || y1 < 0 || y0 >= H) return;
  if (x0 < 0) x0 = 0; if (x1 >= W) x1 = W - 1;
  if (y0 < 0) y0 = 0; if (y1 >= H) y1 = H - 1;

  float cs = cosf(relAngleRad), sn = sinf(relAngleRad);
  float invSc = 1.0f / scalePx;
  float invSy = 1.0f / (ySquash < 0.35f ? 0.35f : ySquash);
  int32_t dLxdX = (int32_t)lroundf(cs * invSc * 65536.0f);
  int32_t dLydX = (int32_t)lroundf(-sn * invSc * 65536.0f);
  int32_t dLxdY = (int32_t)lroundf(sn * invSy * invSc * 65536.0f);
  int32_t dLydY = (int32_t)lroundf(cs * invSy * invSc * 65536.0f);

  float rx0 = (x0 + 0.5f) - sx;
  float ry0 = ((y0 + 0.5f) - sy) * invSy;
  int32_t rowLx = (int32_t)lroundf(((rx0 * cs + ry0 * sn) * invSc + 6.0f) * 65536.0f);
  int32_t rowLy = (int32_t)lroundf(((-rx0 * sn + ry0 * cs) * invSc + 12.0f) * 65536.0f);

  const int lr = isLeft ? 0 : 1;
  const int R2_LIM = 228 * 228;
  const int C = W / 2;

  for (int py = y0; py <= y1; py++, rowLx += dLxdY, rowLy += dLydY) {
    int dyc = py - C;
    uint16_t *row = fb + py * W;
    int32_t lx = rowLx, ly = rowLy;
    for (int px = x0; px <= x1; px++, lx += dLxdX, ly += dLydX) {
      int dxc = px - C;
      if (dxc * dxc + dyc * dyc > R2_LIM) continue;
      int ix = lx >> 16, iy = ly >> 16;
      if ((unsigned)ix >= 12u || (unsigned)iy >= 24u) continue;
      uint8_t mask = readFootMask(lr, frameIdx, ix, iy);
      if (!mask) continue;

      uint32_t a = ((uint32_t)mask * (uint32_t)opacity255) / 15u;
      if (cloudFade > 0) {
        // 淡出时叠加云雾门限消散（内部 SRAM 零 Flash 读取）
        uint8_t cv = cloudSram[((iy & 63) << 6) | ((ix + (lr * 23)) & 63)];
        int rem = (int)a - ((int)cloudFade * (255 - (int)cv >> 1)) / 180;
        if (rem <= 4) continue;
        a = (uint32_t)rem;
      }
      if (night) {
        int ldx = px - lightCx, ldy = py - lightCy;
        int lidx = (ldx * ldx + ldy * ldy) >> 8;
        if (lidx > 255) lidx = 255;
        a = (a * wandLightLut[lidx]) >> 8;
      }
      if (a > 4) {
        // 正片叠底渗纸融合：让羊皮纸纤维从脚印墨水里自然透出
        uint16_t target = night ? mix565(row[px], C_NIGHT_TEXT, 185) : multiply565(row[px], 56);
        row[px] = mix565(row[px], target, a);
      }
    }
  }
}

template<class ProjectFn>
static void drawFootprintsProjected(uint16_t *fb, int W, int H, float viewHdgDeg,
                                    float mapPy, bool night, uint32_t nowMs, float pitchDeg, ProjectFn project) {
  if (!fb) return;
  float viewHdgRad = viewHdgDeg * (float)M_PI / 180.0f;
  int lightCx = W / 2, lightCy = (int)lroundf(mapPy);

  for (int i = 0; i < MAX_PRINTS; i++) {
    const Footprint &fp = prints[i];
    if (!fp.active) continue;
    uint32_t age = nowMs - fp.birthMs;
    if (!fp.pinned && age >= PRINT_LIFE_MS) continue;

    // 4 帧踩踏序列 (0:脚跟轻触 -> 1:脚跟踩实 -> 2:前掌滚落 -> 3:完整鞋底)
    int frameIdx = fp.pinned ? 3 : (int)(age / PRINT_FRAME_MS);
    if (frameIdx > 3) frameIdx = 3;

    uint8_t opacity = 192; // 复刻参考图 opacity: 0.72 柔和墨水渗纸
    uint8_t cloudFade = 0;
    if (!fp.pinned && age > PRINT_HOLD_MS) {
      float t = (float)(age - PRINT_HOLD_MS) / (float)(PRINT_LIFE_MS - PRINT_HOLD_MS);
      opacity = (uint8_t)lroundf((1.0f - t) * 192.0f);
      cloudFade = (uint8_t)lroundf(t * 220.0f);
    }

    float sx = 0.0f, sy = 0.0f, scaleMul = 1.0f;
    if (!project(fp.wx, fp.wy, sx, sy, scaleMul)) continue;
    if (sx < -28 || sx > W + 28 || sy < -28 || sy > H + 28) continue;

    float relAngle = wrapRad(fp.hdgRad - viewHdgRad);
    stampFootprintFb(fb, W, H, sx, sy, relAngle, fp.isLeft != 0, frameIdx,
                     opacity, cloudFade, 1.02f * scaleMul, night, lightCx, lightCy, pitchDeg);
  }
}

// 辅助：在帧缓冲上绘制带透明度的粗线段（用于飞天扫帚与霍格沃茨无马马车）
static inline void drawAlphaLineFb(uint16_t *fb, int W, int H, float x0, float y0, float x1, float y1,
                                   float halfW, uint16_t col, uint8_t alpha) {
  float dx = x1 - x0, dy = y1 - y0;
  float len = sqrtf(dx * dx + dy * dy);
  int steps = max(1, (int)ceilf(len * 1.4f));
  int rad = (int)ceilf(halfW);
  for (int i = 0; i <= steps; i++) {
    float t = (float)i / (float)steps;
    float px = x0 + dx * t, py = y0 + dy * t;
    int ix0 = max(0, (int)floorf(px - rad)), ix1 = min(W - 1, (int)ceilf(px + rad));
    int iy0 = max(0, (int)floorf(py - rad)), iy1 = min(H - 1, (int)ceilf(py + rad));
    for (int y = iy0; y <= iy1; y++) {
      uint16_t *row = fb + y * W;
      float ddy = (y + 0.5f) - py;
      for (int x = ix0; x <= ix1; x++) {
        float ddx = (x + 0.5f) - px;
        float d2 = ddx * ddx + ddy * ddy;
        if (d2 <= halfW * halfW) {
          row[x] = mix565(row[x], col, alpha);
        }
      }
    }
  }
}

// 辅助：在帧缓冲上绘制带描边的填充圆角矩形（用于马车车厢顶视图）
static inline void drawAlphaRoundRectFb(uint16_t *fb, int W, int H, float cx, float cy,
                                        float hw, float hh, float r,
                                        uint16_t fillCol, uint16_t borderCol, uint8_t alpha) {
  int x0 = max(0, (int)floorf(cx - hw - 1)), x1 = min(W - 1, (int)ceilf(cx + hw + 1));
  int y0 = max(0, (int)floorf(cy - hh - 1)), y1 = min(H - 1, (int)ceilf(cy + hh + 1));
  for (int y = y0; y <= y1; y++) {
    uint16_t *row = fb + y * W;
    float py = fabsf((y + 0.5f) - cy);
    for (int x = x0; x <= x1; x++) {
      float px = fabsf((x + 0.5f) - cx);
      float dx = max(px - (hw - r), 0.0f);
      float dy = max(py - (hh - r), 0.0f);
      float sd = sqrtf(dx * dx + dy * dy) - r;
      if (sd > 0.6f) continue;
      uint16_t c = (sd > -1.4f) ? borderCol : fillCol;
      row[x] = mix565(row[x], c, alpha);
    }
  }
}

// 辅助：在帧缓冲上绘制带 3D 俯仰透视变形的线段（局部坐标相对于 cx,cy）
static inline void drawAlphaLinePitchFb(uint16_t *fb, int W, int H, float cx, float cy,
                                        float lx0, float ly0, float lx1, float ly1,
                                        float halfW, uint16_t col, uint8_t alpha, float pitchDeg) {
  float x0, y0, p0, x1, y1, p1;
  projectPitchPt(cx, cy, lx0, ly0, pitchDeg, x0, y0, p0);
  projectPitchPt(cx, cy, lx1, ly1, pitchDeg, x1, y1, p1);
  float avgP = 0.5f * (p0 + p1);
  drawAlphaLineFb(fb, W, H, x0, y0, x1, y1, halfW * avgP, col, alpha);
}

// 辅助：在帧缓冲上绘制带 3D 俯仰透视梯形形变的圆角矩形（局部中心 lxCenter, lyCenter）
static inline void drawAlphaRoundRectPitchFb(uint16_t *fb, int W, int H, float cx, float cy,
                                             float lxCenter, float lyCenter, float hw, float hh, float r,
                                             uint16_t fillCol, uint16_t borderCol, uint8_t alpha, float pitchDeg) {
  if (pitchDeg >= 88.5f) {
    drawAlphaRoundRectFb(fb, W, H, cx + lxCenter, cy + lyCenter, hw, hh, r, fillCol, borderCol, alpha);
    return;
  }
  float p = constrain(pitchDeg, 20.0f, 88.5f);
  float tiltT = (90.0f - p) / 70.0f;
  float scaleY = 0.45f + 0.55f * sinf(p * 0.0174532925f);
  float tx0, tyTop, pTop, tx1, tyBot, pBot;
  projectPitchPt(cx, cy, lxCenter, lyCenter - hh - 1.5f, pitchDeg, tx0, tyTop, pTop);
  projectPitchPt(cx, cy, lxCenter, lyCenter + hh + 1.5f, pitchDeg, tx1, tyBot, pBot);
  float maxHalfW = hw * pBot + 2.0f;
  int x0 = max(0, (int)floorf(cx + lxCenter * pBot - maxHalfW));
  int x1 = min(W - 1, (int)ceilf(cx + lxCenter * pBot + maxHalfW));
  int y0 = max(0, (int)floorf(tyTop));
  int y1 = min(H - 1, (int)ceilf(tyBot));
  for (int y = y0; y <= y1; y++) {
    uint16_t *row = fb + y * W;
    // 反算局部 ly
    float dy = (y + 0.5f) - cy;
    float approxLy = dy / (scaleY < 0.35f ? 0.35f : scaleY);
    float ly = dy / (scaleY * (1.0f + (approxLy / 60.0f) * 0.12f * tiltT));
    float persp = constrain(1.0f + (ly / 28.0f) * 0.30f * tiltT, 0.65f, 1.35f);
    float py = fabsf(ly - lyCenter);
    if (py > hh + 1.2f) continue;
    for (int x = x0; x <= x1; x++) {
      float lx = ((x + 0.5f) - cx) / persp;
      float px = fabsf(lx - lxCenter);
      float dx = max(px - (hw - r), 0.0f);
      float ddy = max(py - (hh - r), 0.0f);
      float sd = sqrtf(dx * dx + ddy * ddy) - r;
      if (sd > 0.6f) continue;
      uint16_t c = (sd > -1.4f) ? borderCol : fillCol;
      row[x] = mix565(row[x], c, alpha);
    }
  }
}

// 骑行/摩托模式专属：飞天扫帚（支持 3D 俯仰透视形变）
static void drawBroomstickFb(uint16_t *fb, int W, int H, float cx, float cy,
                             bool night, bool moving, uint32_t nowMs, float pitchDeg = 90.0f) {
  uint16_t woodDark  = night ? 0xD5AA : C_INK_DARK;
  uint16_t woodMid   = night ? 0xB467 : C_INK_MID;
  uint16_t twigLight = night ? 0xF6F3 : C_GOLD;
  uint16_t bindCol   = night ? C_NIGHT_ACCENT : C_ACCENT;
  uint16_t windCol   = night ? C_NIGHT_GLOW : C_HALO_DAY;

  float sway = moving ? sinf(nowMs * 0.011f) * 2.2f : sinf(nowMs * 0.0025f) * 0.6f;

  // 飞行风痕（移动时从扫帚尾部向后飘散）
  if (moving) {
    float p1 = fmodf(nowMs * 0.028f, 14.0f);
    float p2 = fmodf(nowMs * 0.028f + 7.0f, 14.0f);
    drawAlphaLinePitchFb(fb, W, H, cx, cy, -7.0f + sway * 0.5f, 20.0f + p1,
                         -9.0f + sway * 0.8f, 27.0f + p1, 0.9f, windCol, 110, pitchDeg);
    drawAlphaLinePitchFb(fb, W, H, cx, cy, 6.0f + sway * 0.5f, 19.0f + p2,
                         8.0f + sway * 0.8f, 26.0f + p2, 0.9f, windCol, 110, pitchDeg);
    drawAlphaLinePitchFb(fb, W, H, cx, cy, sway * 0.4f, 23.0f + p1 * 0.6f,
                         sway * 0.6f, 30.0f + p1 * 0.6f, 0.8f, twigLight, 95, pitchDeg);
  }

  // 尾枝扇形展开（先画底枝，再画亮枝层次）
  const float tailOffsets[5] = {-7.5f, -3.8f, 0.0f, 3.8f, 7.5f};
  for (int i = 0; i < 5; i++) {
    float tipLx = tailOffsets[i] + sway;
    float tipLy = 21.0f - fabsf(tailOffsets[i]) * 0.35f;
    drawAlphaLinePitchFb(fb, W, H, cx, cy, 0.0f, 6.0f, tipLx, tipLy, (i == 2) ? 1.8f : 1.5f, woodDark, 235, pitchDeg);
    drawAlphaLinePitchFb(fb, W, H, cx, cy, 0.0f, 7.0f, tipLx * 0.92f, tipLy - 1.5f, 0.9f,
                         (i % 2 == 0) ? twigLight : woodMid, 215, pitchDeg);
  }

  // 扫帚木柄（从前段微微尖锐延伸到尾部）
  drawAlphaLinePitchFb(fb, W, H, cx, cy, 0.0f, -20.0f, 0.0f, 7.0f, 2.5f, woodDark, 245, pitchDeg);
  drawAlphaLinePitchFb(fb, W, H, cx, cy, -0.5f, -18.0f, -0.5f, 6.0f, 1.0f, twigLight, 150, pitchDeg);
  // 扫帚尖端小轮廓
  drawAlphaLinePitchFb(fb, W, H, cx, cy, 0.0f, -22.0f, 0.0f, -18.0f, 1.5f, woodDark, 235, pitchDeg);

  // 暗红/暗金捆扎环
  drawAlphaLinePitchFb(fb, W, H, cx, cy, -3.6f, 5.5f, 3.6f, 5.5f, 1.7f, bindCol, 245, pitchDeg);
  drawAlphaLinePitchFb(fb, W, H, cx, cy, -3.2f, 8.0f, 3.2f, 8.0f, 1.3f, C_GOLD, 235, pitchDeg);
}

// 驾车模式专属：霍格沃茨无马马车顶视图（绝不画马，支持 3D 俯仰透视形变）
static void drawThestralCarriageFb(uint16_t *fb, int W, int H, float cx, float cy,
                                   bool night, bool moving, uint32_t nowMs, float pitchDeg = 90.0f) {
  uint16_t inkDark  = night ? 0xE651 : C_INK_DARK;
  uint16_t roofFill = night ? 0x4984 : 0x5A03;
  uint16_t roofTrim = night ? C_NIGHT_GLOW : C_GOLD;
  uint16_t wheelCol = night ? 0xF6F3 : C_INK_DARK;
  uint16_t crestCol = night ? C_NIGHT_ACCENT : C_ACCENT;
  uint16_t mistCol  = night ? C_NIGHT_GLOW : C_HALO_DAY;

  float bob = moving ? sinf(nowMs * 0.012f) * 0.9f : 0.0f;

  // 前方“看不见的夜骐”疾风微痕（完全留空不画马，仅在移动时于车辕前方泛起两道轻风）
  if (moving) {
    float p = fmodf(nowMs * 0.025f, 10.0f);
    drawAlphaLinePitchFb(fb, W, H, cx, cy, -6.0f, bob - 25.0f - p * 0.4f,
                         -4.0f, bob - 30.0f - p * 0.4f, 0.8f, mistCol, 85, pitchDeg);
    drawAlphaLinePitchFb(fb, W, H, cx, cy, 6.0f, bob - 25.0f - p * 0.4f,
                         4.0f, bob - 30.0f - p * 0.4f, 0.8f, mistCol, 85, pitchDeg);
  }

  // 两根伸向前方的空车辕（前面留白，体现看不见的夜骐拉车）
  drawAlphaLinePitchFb(fb, W, H, cx, cy, -4.5f, bob - 10.0f, -5.5f, bob - 23.0f, 1.3f, inkDark, 235, pitchDeg);
  drawAlphaLinePitchFb(fb, W, H, cx, cy, 4.5f, bob - 10.0f, 5.5f, bob - 23.0f, 1.3f, inkDark, 235, pitchDeg);
  // 车辕前端细横木
  drawAlphaLinePitchFb(fb, W, H, cx, cy, -6.5f, bob - 19.5f, 6.5f, bob - 19.5f, 1.1f, roofTrim, 225, pitchDeg);

  // 四只木制车轮（左右对称分布在车厢外侧）
  const float wheelX = 11.2f;
  const float frontWY = bob - 6.5f;
  const float rearWY  = bob + 7.5f;
  drawAlphaRoundRectPitchFb(fb, W, H, cx, cy, -wheelX, frontWY, 2.0f, 4.0f, 1.2f, wheelCol, inkDark, 240, pitchDeg);
  drawAlphaRoundRectPitchFb(fb, W, H, cx, cy,  wheelX, frontWY, 2.0f, 4.0f, 1.2f, wheelCol, inkDark, 240, pitchDeg);
  drawAlphaRoundRectPitchFb(fb, W, H, cx, cy, -wheelX, rearWY,  2.2f, 4.6f, 1.2f, wheelCol, inkDark, 240, pitchDeg);
  drawAlphaRoundRectPitchFb(fb, W, H, cx, cy,  wheelX, rearWY,  2.2f, 4.6f, 1.2f, wheelCol, inkDark, 240, pitchDeg);

  // 前后车轴细线
  drawAlphaLinePitchFb(fb, W, H, cx, cy, -wheelX, frontWY, wheelX, frontWY, 0.9f, inkDark, 210, pitchDeg);
  drawAlphaLinePitchFb(fb, W, H, cx, cy, -wheelX, rearWY,  wheelX, rearWY,  0.9f, inkDark, 210, pitchDeg);

  // 车厢主体（深焦褐圆角木厢 + 暖金描边）
  drawAlphaRoundRectPitchFb(fb, W, H, cx, cy, 0.0f, bob + 0.5f, 8.8f, 11.8f, 3.2f, roofFill, inkDark, 245, pitchDeg);
  // 车顶内嵌金边线框
  drawAlphaRoundRectPitchFb(fb, W, H, cx, cy, 0.0f, bob + 0.5f, 6.2f, 8.8f, 2.0f, roofFill, roofTrim, 220, pitchDeg);
  // 车顶正中暗红蜡封徽记（呼应霍格沃茨）
  drawAlphaLinePitchFb(fb, W, H, cx, cy, 0.0f, bob - 2.0f, 0.0f, bob + 3.0f, 2.4f, crestCol, 235, pitchDeg);
  drawAlphaLinePitchFb(fb, W, H, cx, cy, -2.0f, bob + 0.5f, 2.0f, bob + 0.5f, 1.0f, roofTrim, 230, pitchDeg);
}

// 活点地图当前位置绘制：步行=脚印+菱形，骑行/摩托=飞天扫帚，驾车=无马马车（夜骐），全部支持 3D 俯仰透视
static void drawCurrentWalker(uint16_t *fb, int W, int H, float cx, float cy,
                              bool night, uint32_t nowMs, uint8_t vehicleMode = 3, float speedKmh = 0.0f,
                              float pitchDeg = 90.0f) {
  if (!fb) return;
  bool moving = (speedKmh >= 1.5f) || (lastMoveMs && ((nowMs - lastMoveMs) < 1500));
  float ySquash = marauderScaleY(pitchDeg);

  // 静止回应：在驻足点外泛起一圈克制的暖金呼吸微圈（随俯仰视角压成贴地椭圆）
  if (!moving) {
    float phase = 0.5f + 0.5f * sinf(nowMs * 0.0028f);
    float rr = ((vehicleMode == 3) ? 14.0f : 22.0f) + phase * 6.0f;
    uint8_t alpha = (uint8_t)lroundf(42.0f + (1.0f - phase) * 58.0f);
    uint16_t ringCol = night ? C_NIGHT_GLOW : C_GOLD;
    int icx = (int)lroundf(cx), icy = (int)lroundf(cy);
    for (int k = 0; k < 28; k++) {
      float ang = k * (2.0f * (float)M_PI / 28.0f);
      int rx = icx + (int)lroundf(cosf(ang) * rr);
      int ry = icy + (int)lroundf(sinf(ang) * rr * ySquash);
      if ((unsigned)rx < (unsigned)W && (unsigned)ry < (unsigned)H) {
        fb[ry * W + rx] = mix565(fb[ry * W + rx], ringCol, alpha);
      }
    }
  }

  // 骑行/摩托：飞天扫帚
  if (vehicleMode == 1 || vehicleMode == 2) {
    drawBroomstickFb(fb, W, H, cx, cy, night, moving, nowMs, pitchDeg);
    return;
  }
  // 驾车：霍格沃茨无马马车（看不见的夜骐拉车，绝不画马）
  if (vehicleMode == 0) {
    drawThestralCarriageFb(fb, W, H, cx, cy, night, moving, nowMs, pitchDeg);
    return;
  }

  // 步行：静止且无活跃脚印时显示驻足双脚 + 小暗红菱形方向标（均贴地透视）
  bool anyVisible = false;
  for (int i = 0; i < MAX_PRINTS; i++) {
    if (prints[i].active) { anyVisible = true; break; }
  }
  if (!moving && !anyVisible) {
    int lightCx = (int)lroundf(cx), lightCy = (int)lroundf(cy);
    stampFootprintFb(fb, W, H, cx - 6.0f, cy - 2.0f * ySquash, -0.08f, true,  3, 185, 0, 1.0f, night, lightCx, lightCy, pitchDeg);
    stampFootprintFb(fb, W, H, cx + 6.0f, cy + 3.0f * ySquash,  0.08f, false, 3, 185, 0, 1.0f, night, lightCx, lightCy, pitchDeg);
  }

  uint16_t pinCol = night ? C_NIGHT_ACCENT : C_ACCENT;
  uint16_t rimCol = night ? C_NIGHT_GLOW : C_HALO_DAY;
  int px = (int)lroundf(cx), py = (int)lroundf(cy);
  int dyMax = max(3, (int)lroundf(5.0f * ySquash));
  for (int dy = -dyMax; dy <= dyMax; dy++) {
    int hw = (int)lroundf(5.0f * (1.0f - (float)abs(dy) / (float)(dyMax + 0.01f)));
    int y = py + dy;
    if ((unsigned)y >= (unsigned)H) continue;
    for (int dx = -hw; dx <= hw; dx++) {
      int x = px + dx;
      if ((unsigned)x >= (unsigned)W) continue;
      bool edge = (abs(dx) == hw || abs(dy) == dyMax);
      fb[y * W + x] = edge ? rimCol : pinCol;
    }
  }
}

// ---- 4. 古典印章、手绘罗盘与云雾显现转场 ----
template<class Graphics>
static void drawDestSeal(Graphics *g, float px, float py, bool outside, float hdgToDest, bool night) {
  uint16_t waxCol  = night ? C_NIGHT_ACCENT : C_ACCENT;
  uint16_t ringCol = night ? C_NIGHT_GLOW   : C_INK_DARK;
  uint16_t goldCol = night ? 0xE670         : C_GOLD;
  int ix = (int)lroundf(px), iy = (int)lroundf(py);
  if (outside) {
    g->fillCircle(ix, iy, 10, ringCol);
    g->fillCircle(ix, iy, 8, waxCol);
    g->drawCircle(ix, iy, 5, goldCol);
    float ax = px + cosf(hdgToDest) * 14.0f;
    float ay = py + sinf(hdgToDest) * 14.0f;
    float bx = px + cosf(hdgToDest + 0.55f) * 8.0f;
    float by = py + sinf(hdgToDest + 0.55f) * 8.0f;
    float cx2 = px + cosf(hdgToDest - 0.55f) * 8.0f;
    float cy2 = py + sinf(hdgToDest - 0.55f) * 8.0f;
    g->fillTriangle((int)ax, (int)ay, (int)bx, (int)by, (int)cx2, (int)cy2, waxCol);
  } else {
    g->fillCircle(ix, iy, 13, ringCol);
    g->fillCircle(ix, iy, 11, waxCol);
    g->drawCircle(ix, iy, 8, goldCol);
    g->drawLine(ix - 5, iy, ix + 5, iy, goldCol);
    g->drawLine(ix, iy - 5, ix, iy + 5, goldCol);
    g->fillCircle(ix, iy, 2, ringCol);
  }
}

template<class Graphics>
static void drawCompassNorth(Graphics *g, int cxScreen, float hdgDeg, bool night) {
  float a = hdgDeg * (float)M_PI / 180.0f;
  float nx = cxScreen - sinf(a) * 194.0f;
  float ny = cxScreen - cosf(a) * 194.0f;
  float ux = -sinf(a), uy = -cosf(a);
  float rx = -uy, ry = ux;
  int x0 = (int)lroundf(nx + ux * 13.0f), y0 = (int)lroundf(ny + uy * 13.0f);
  int x1 = (int)lroundf(nx - ux * 13.0f), y1 = (int)lroundf(ny - uy * 13.0f);
  int xl = (int)lroundf(nx - rx * 6.0f),  yl = (int)lroundf(ny - ry * 6.0f);
  int xr = (int)lroundf(nx + rx * 6.0f),  yr = (int)lroundf(ny + ry * 6.0f);

  uint16_t rim = night ? C_NIGHT_GLOW : C_HALO_DAY;
  g->fillCircle((int)lroundf(nx), (int)lroundf(ny), 14, night ? C_NIGHT_EDGE : C_PARCH_LIGHT);
  g->drawCircle((int)lroundf(nx), (int)lroundf(ny), 14, night ? C_GOLD : C_INK_DARK);
  g->fillTriangle(x0, y0, xl, yl, xr, yr, night ? C_NIGHT_ACCENT : C_ACCENT);
  g->fillTriangle(x1, y1, xl, yl, xr, yr, night ? C_INK_MID : C_INK_DARK);
  g->drawTriangle(x0, y0, xl, yl, xr, yr, rim);
  g->fillCircle((int)lroundf(nx), (int)lroundf(ny), 2, night ? C_NIGHT_GLOW : C_GOLD);
}

// 古典黄铜星象外框（借鉴 exploration-atlas gilded-atlas-frame，极低开销）
template<class Graphics>
static void drawAtlasFrame(Graphics *g, int cxScreen, float hdgDeg, bool night) {
  uint16_t outerCol = night ? C_INK_MID : C_INK_DARK;
  uint16_t brassCol = night ? C_GOLD    : C_GOLD;
  uint16_t tickCol  = night ? 0x9C65    : C_INK_MID;
  // 双层细制图环
  g->drawCircle(cxScreen, cxScreen, 226, outerCol);
  g->drawCircle(cxScreen, cxScreen, 219, brassCol);
  // 随航向轻旋的刻度与星象菱标
  float baseRad = -hdgDeg * (float)M_PI / 180.0f;
  for (int i = 0; i < 24; i++) {
    float a = baseRad + i * (2.0f * (float)M_PI / 24.0f);
    float ca = cosf(a), sa = sinf(a);
    bool isCardinal = (i % 6) == 0;
    bool isMajor    = (i % 3) == 0;
    int r0 = isCardinal ? 211 : (isMajor ? 214 : 217);
    int r1 = 225;
    int x0 = cxScreen + (int)lroundf(sa * r0);
    int y0 = cxScreen - (int)lroundf(ca * r0);
    int x1 = cxScreen + (int)lroundf(sa * r1);
    int y1 = cxScreen - (int)lroundf(ca * r1);
    g->drawLine(x0, y0, x1, y1, isMajor ? brassCol : tickCol);
    if (isCardinal && i != 0) {
      // 四方小黄铜菱形星标（0° 位置留给手绘北向罗盘）
      int sx = cxScreen + (int)lroundf(sa * 212.0f);
      int sy = cxScreen - (int)lroundf(ca * 212.0f);
      g->fillCircle(sx, sy, 2, brassCol);
    }
  }
}

// 弱 GPS 信号时在圆屏边缘聚拢柔和魔法烟雾（不遮住地图中心目标与按钮）
static void drawWeakSignalMist(uint16_t *fb, int W, int H, bool night, uint32_t nowMs) {
  if (!fb) return;
  const int C = W / 2;
  const int drift = (int)(nowMs >> 7);
  uint16_t mistCol = night ? 0x39A6 : 0xF757;
  for (int y = 0; y < H - 1; y += 2) {
    int dy = y - C;
    int dy2 = dy * dy;
    uint16_t *row0 = fb + y * W;
    uint16_t *row1 = row0 + W;
    for (int x = 0; x < W - 1; x += 2) {
      int dx = x - C;
      int d2 = dx * dx + dy2;
      if (d2 < 176 * 176 || d2 > 232 * 232) continue;
      uint8_t cld = sampleCloud((x >> 2) + drift, (y >> 2) - (drift >> 1));
      int ring = (d2 - 176 * 176) >> 8; // 0..90
      uint32_t a = (uint32_t)((cld * ring) >> 8);
      if (a > 125) a = 125;
      if (a < 8) continue;
      row0[x]     = mix565(row0[x], mistCol, a);
      row0[x + 1] = mix565(row0[x + 1], mistCol, a);
      row1[x]     = mix565(row1[x], mistCol, a);
      row1[x + 1] = mix565(row1[x + 1], mistCol, a);
    }
  }
}

// 魔雾散开显现转场 (1500ms, 2x2 块处理)：墨水从真实空白羊皮纸中如魔雾散开般浮现
static void drawScrollTransition(uint16_t *fb, int W, int H, bool night, uint32_t nowMs) {
  if (!fb || !themeEnterAt) return;
  uint32_t el = nowMs - themeEnterAt;
  if (el >= THEME_OPEN_MS) { themeEnterAt = 0; return; }
  float p = (float)el / (float)THEME_OPEN_MS;
  float ease = p * p * (3.0f - 2.0f * p);
  int thresh = (int)lroundf(260.0f - ease * 300.0f); // 260 -> -40：首帧全空白，末帧全清晰
  const int C = W / 2;
  const int R2_LIM = 232 * 232;
  for (int y = 0; y < H - 1; y += 2) {
    int dy = y - C;
    uint16_t *row0 = fb + y * W;
    uint16_t *row1 = row0 + W;
    for (int x = 0; x < W - 1; x += 2) {
      int dx = x - C;
      if (dx * dx + dy * dy > R2_LIM) continue;
      uint8_t cld = sampleCloud(x >> 2, y >> 2);
      int diff = (int)cld + thresh - 128;
      if (diff <= 0) continue;
      uint32_t fogA = (uint32_t)min(255, diff * 3);
      uint16_t blank = night ? applyLightAtPixel(samplePaper(x, y), x, y, C, C, true, 10) : samplePaper(x, y);
      if (fogA >= 254u) {
        row0[x] = row0[x + 1] = row1[x] = row1[x + 1] = blank;
      } else {
        row0[x]     = mix565(row0[x], blank, fogA);
        row0[x + 1] = mix565(row0[x + 1], blank, fogA);
        row1[x]     = mix565(row1[x], blank, fogA);
        row1[x + 1] = mix565(row1[x + 1], blank, fogA);
      }
    }
  }
}

} // namespace MarauderMap
