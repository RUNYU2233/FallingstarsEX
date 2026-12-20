// 必须在引入 YRpp 头之前取消 windows.h 的 DrawText 宏（与 CinematicBars 同因）。
#include <windows.h>
#undef DrawText

#include "Transitions.h"

#include <Core/Logging.h>
#include <Core/DrawHelpers.h> // FS::Draw::SmoothStep / Clamp01

#include <new>       // std::nothrow
#include <stdio.h>   // _snprintf_s
#include <string.h>  // memcpy
#include <math.h>    // sqrtf

#include <VocClass.h> // 碎裂音效（按名字查找 + 播放）
#include <Core/Module.h>

// DSurface / CCINIClass / Drawing（COLOR_BLACK / ColorStruct）等由 Transitions.h 的 <YRpp.h> 提供

// ===========================================================================
// Transitions（更多转场）实现 —— 触发结果 536
// ===========================================================================

namespace FS
{
	namespace Transitions
	{
		static bool s_active = false; // 是否处于播放周期
		static int  s_elapsed = 0;    // 已播放帧数
		static int  s_total = 0;      // 本次总帧数
		static int  s_type = Type_Fade; // 本次转场类型

		// 类型 3/5：指挥区快照（RGB565，行主序）
		static WORD* s_snap = nullptr;
		static int   s_snapW = 0;
		static int   s_snapH = 0;
		static bool  s_captured = false;

		// ---- 类型 5：整屏旋转坠落（无额外全局状态，复用 s_snap）----

		// ---- 类型 3：玻璃碎裂几何（撞点放射裂纹 + 同心环 → 不规则碎片）----
		static constexpr int kRings = 5;      // 同心环数
		static constexpr int kSectors = 14;   // 放射扇区数
		static constexpr int kMaxShards = kRings * kSectors;

		static BYTE* s_shardId = nullptr;     // w*h：每像素所属碎片 id（无 = 不画）
		static int   s_cx = 0;                // 碎裂中心（快照局部坐标）
		static int   s_cy = 0;
		static float s_ringR[kRings + 1][kSectors]; // 每扇区各自的环半径（不规则）
		static float s_sectT[kSectors + 1];         // 扇区角度边界（抖动）

		// 确定性伪随机（保证几何稳定，不随帧变化）
		static float Hash01(int i)
		{
			unsigned int h = static_cast<unsigned int>(i) * 2654435761u;
			h ^= h >> 13; h *= 1274126177u; h ^= h >> 16;
			return (h & 0xFFFFu) / 65536.0f;
		}

		// ---- 类型 4/6：快速伪随机（xorshift32）----
		//   雪花屏 / 信号干扰都需要每帧不同的随机量；用一个模块级雪花种子即可
		//   （对画面效果而言无周期性要求，且比 rand() 快得多）。
		static unsigned int s_rng = 0x9E3779B9u;

		static inline unsigned int NextRand()
		{
			unsigned int x = s_rng;
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			s_rng = x;
			return x;
		}

		/// <summary>把 0..1 的值夹紧。</summary>
		using FS::Draw::Clamp01;

		/// <summary>
		/// 类型 4/6 的"强度包络"：前 NoiseFadeInRatio 淡入、后 NoiseFadeOutRatio 淡出、
		/// 中间保持满强度。p = 0..1 的总体进度。
		/// </summary>
		static float NoiseEnvelope(float p)
		{
			if (p <= 0.0f) return 0.0f;
			if (p >= 1.0f) return 0.0f;

			if (p < NoiseFadeInRatio)
				return Clamp01(p / NoiseFadeInRatio);

			const float outStart = 1.0f - NoiseFadeOutRatio;
			if (p > outStart)
				return Clamp01((1.0f - p) / NoiseFadeOutRatio);

			return 1.0f;
		}

		// ---- 类型 3/5：碎裂音效 ----
		//   音效名 = rules 的 [General] TurnBackGroundShatterSound（soundmd/soundmo.ini
		//   里的注册名），默认 "GlassBreak"。找不到（FindIndex<0）就不播，绝不越界。
		static int  s_shatterSnd = -1;          // 解析到的 VocClass 索引；-1 = 无
		static bool s_shatterSndPlayed = false; // 本次转场是否已播过

		static void ResolveShatterSound()
		{
			char name[64] = { 0 };

			// INI_Rules 是 CCINIClass*（指针）；INI_RA2MD 是 CCINIClass（对象）
			CCINIClass::INI_Rules->ReadString("General", "TurnBackGroundShatterSound", "GlassBreak", name);

			if (!name[0])
			{
				// rules 里没写 → 再看 RA2MD.ini
				CCINIClass::INI_RA2MD.ReadString("General", "TurnBackGroundShatterSound", "", name);
			}

			s_shatterSnd = -1;
			if (name[0])
			{
				s_shatterSnd = VocClass::FindIndex(name);
				if (s_shatterSnd < 0)
				{
					FS_LOG("[FallingStars] Transitions: 找不到碎裂音效 \"%s\"（检查 sound(md/mo).ini 是否注册）\n", name);
				}
				else
				{
					FS_LOG("[FallingStars] Transitions: 碎裂音效 \"%s\" → VocClass 索引 %d\n", name, s_shatterSnd);
				}
			}
		}

		// -------------------------------------------------------------------
		// 读取时长（帧）：rules 的 [General] TurnBackGroundTimeN。
		//   先查 rules（INI_Rules = rulesmd.ini），再兜底查 INI_RA2MD；
		//   都没配 → 默认 180 帧（3 秒）。clamp 到 [MinFrames, MaxFrames]。
		// -------------------------------------------------------------------
		static int GetDuration(int type)
		{
			if (type < 1) type = 1;
			if (type > Type_Flash) type = Type_Flash;

			const int def = (type == Type_Drop) ? DropDefaultFrames
				: (type == Type_Flash ? FlashDefaultFrames : DefaultFrames);

			char key[32];
			_snprintf_s(key, sizeof(key), _TRUNCATE, "TurnBackGroundTime%d", type);

			// INI_Rules 是 CCINIClass*（指针）；INI_RA2MD 是 CCINIClass（对象）
			int raw = CCINIClass::INI_Rules->ReadInteger("General", key, def);
			if (raw == def)
			{
				// rules 里没写（或正好等于默认值）→ 再看 RA2MD.ini，兼容两种放置位置
				const int alt = CCINIClass::INI_RA2MD.ReadInteger("General", key, def);
				if (alt != def)
					raw = alt;
			}

			if (raw < MinFrames) return MinFrames;
			if (raw > MaxFrames) return MaxFrames;
			return raw;
		}

		// 缓动：smoothstep —— 首尾慢、中间快
		using FS::Draw::SmoothStep;

		static void FreeSnapshot()
		{
			delete[] s_snap;
			s_snap = nullptr;
			delete[] s_shardId;
			s_shardId = nullptr;
			s_snapW = 0;
			s_snapH = 0;
			s_captured = false;
		}

		// -------------------------------------------------------------------
		// 类型 3 / 5 第一步：把指挥区当前像素整块拷进 s_snap。
		//   Lock(X,Y) 返回 (X,Y) 处首像素（WORD*），行距 = GetPitch()/sizeof(WORD)。
		//   buildShards = 类型 3 才需要（逐像素碎片归属，O(w*h) 含 atan2/sqrt，
		//   只做一次；类型 5 只用整块快照，跳过可省下这笔开销）。
		// -------------------------------------------------------------------
		// -------------------------------------------------------------------
		// 建立玻璃碎裂几何：以 (cx,cy) 为撞击点，放射裂纹（扇区，角度抖动）
		//   × 同心环（半径非线性 + 每扇区抖动）→ 不规则碎片；逐像素写入碎片 id。
		//   只在捕获快照时做一次（含 atan2/sqrt 的 O(w*h) 单次开销），之后每帧复用。
		// -------------------------------------------------------------------
		static void BuildShards(int w, int h)
		{
			// 撞击点：略偏左上，更像真实撞击
			s_cx = w * 2 / 5;
			s_cy = h * 2 / 5;

			const float twoPi = 6.2831853f;

			// 扇区角度边界：等分 + 抖动，最后归一化到 2π
			const float base = twoPi / kSectors;
			s_sectT[0] = 0.0f;
			for (int j = 0; j < kSectors; ++j)
			{
				const float jit = (Hash01(j * 7 + 1) - 0.5f) * base * 0.7f;
				s_sectT[j + 1] = s_sectT[j] + base + jit;
			}
			const float tot = s_sectT[kSectors];
			for (int j = 1; j <= kSectors; ++j)
				s_sectT[j] *= twoPi / tot;

			// 最大半径 = 撞击点到最远角的距离（保证整个画面都被碎片覆盖）
			float rmax = 0.0f;
			const float corners[4][2] = { {0,0}, {(float)w,0}, {0,(float)h}, {(float)w,(float)h} };
			for (int i = 0; i < 4; ++i)
			{
				const float ddx = corners[i][0] - s_cx;
				const float ddy = corners[i][1] - s_cy;
				const float d = sqrtf(ddx * ddx + ddy * ddy);
				if (d > rmax) rmax = d;
			}
			rmax *= 1.02f;

			// 环半径：非线性（内密外疏） + 每扇区抖动
			for (int k = 0; k <= kRings; ++k)
			{
				const float t = static_cast<float>(k) / kRings;
				const float rr = rmax * powf(t, 1.35f);
				for (int j = 0; j < kSectors; ++j)
				{
					if (k == 0)            s_ringR[k][j] = 0.0f;
					else if (k == kRings)  s_ringR[k][j] = rmax;
					else
					{
						const float jit = 1.0f + (Hash01(k * 31 + j * 13 + 5) - 0.5f) * 0.5f;
						s_ringR[k][j] = rr * jit;
					}
				}
			}

			// 逐像素归属
			for (int y = 0; y < h; ++y)
			{
				BYTE* row = s_shardId + static_cast<size_t>(y) * w;
				const float ry = static_cast<float>(y) - s_cy;
				for (int x = 0; x < w; ++x)
				{
					const float rx = static_cast<float>(x) - s_cx;
					const float r = sqrtf(rx * rx + ry * ry);
					float th = atan2f(ry, rx);
					if (th < 0.0f) th += twoPi;

					int j = 0;
					while (j < kSectors - 1 && th >= s_sectT[j + 1]) ++j;

					int k = 0;
					while (k < kRings - 1 && r >= s_ringR[k + 1][j]) ++k;

					row[x] = static_cast<BYTE>(k * kSectors + j);
				}
			}
		}

		// -------------------------------------------------------------------
		// 类型 5：整屏旋转坠落（抛物线轨迹版）。
		//   把冻结快照作为单一刚体，逐帧做"反向映射"刚体变换：
		//     · 平移 T(u)：整屏中心沿一条【开口向下的抛物线】运动 ——
		//         X(u) = u·DriftX·w
		//         Y(u) = u·DropY·h  -  4·ArcHump·h·u·(1-u)
		//       即向右飞、中途微微上拱、再加速落向右下（∩ 形轨迹）；
		//       右支末端（u=1）指向【最右下角】方向（DriftX·w 右、DropY·h 下）。
		//     · 旋转：绕一个【固定枢轴】Pp=(cx - PivotLeft·w, cy) 顺时针旋转
		//       ang = te·RotateDropMaxAngle（度→弧度）。该枢轴位于抛物线对称轴
		//       左侧（cx - PivotLeft·w < cx + u*·DriftX·w），符合"旋转中心在轴左"。
		//   对目标（Composite）每个像素，用逆变换回采样快照像素 → 无空洞；
		//   采样落空的像素（画面已移走）保留引擎本帧实时画面（露出现场）。
		//   te = t^RotateDropAccel（整体同步）。t=0：原样（冻结）；t=1：完全出界。
		// -------------------------------------------------------------------
		static void DrawRotateDrop(DSurface* surf, const RectangleStruct& vb, float t)
		{
			if (!surf || !s_snap)
				return;

			WORD* base = static_cast<WORD*>(surf->Lock(vb.X, vb.Y));
			if (!base)
				return;

			const int pitchW = surf->GetPitch() / static_cast<int>(sizeof(WORD));
			const int w = s_snapW;
			const int h = s_snapH;
			if (w <= 0 || h <= 0)
			{
				surf->Unlock();
				return;
			}

			const float te = (RotateDropAccel == 1.0f) ? t : powf(t, RotateDropAccel);

			const float cx = static_cast<float>(w) * 0.5f;
			const float cy = static_cast<float>(h) * 0.5f;

			// 旋转枢轴（固定点，位于抛物线对称轴左侧）
			const float px = cx - RotateDropPivotLeft * static_cast<float>(w);
			const float py = cy;

			const float ang = te * RotateDropMaxAngle * 3.1415926535897932f / 180.0f;
			const float c = cosf(ang);
			const float s = sinf(ang);

			// 抛物线平移：X 单调右行；Y = 直线下落项 - 拱形上凸项（∩ 轨迹）
			const float DX = RotateDropDriftX * static_cast<float>(w);
			const float DY = RotateDropDropY  * static_cast<float>(h);
			const float Tx = te * DX;
			const float Ty = te * (DY - 4.0f * RotateDropArcHump * static_cast<float>(h) * (1.0f - te));

			for (int y = 0; y < h; ++y)
			{
				WORD* dstRow = base + static_cast<size_t>(y) * pitchW;
				// 目标像素相对枢轴、扣除平移
				const float b = static_cast<float>(y) - py - Ty;
				for (int x = 0; x < w; ++x)
				{
					const float a = static_cast<float>(x) - px - Tx;
					// 逆旋转（转置矩阵）回快照坐标
					const float rx = a * c + b * s;
					const float ry = -a * s + b * c;
					const float sx = rx + px;
					const float sy = ry + py;

					const int ix = static_cast<int>(sx);
					const int iy = static_cast<int>(sy);
					if (ix >= 0 && ix < w && iy >= 0 && iy < h)
						dstRow[x] = s_snap[static_cast<size_t>(iy) * w + ix];
					// 采样落空 → 不写，保留引擎本帧实时画面（露出现场）
				}
			}

			surf->Unlock();
		}


		// -------------------------------------------------------------------
		// 类型 3 第一步：把指挥区当前像素整块拷进 s_snap。
		//   Lock(X,Y) 返回 (X,Y) 处首像素（WORD*），行距 = GetPitch()/sizeof(WORD)。
		//   buildShards = 类型 3 需要逐像素碎片几何（类型 5 只用整块快照，不额外算几何）。
		// -------------------------------------------------------------------
		static void CaptureSnapshot(DSurface* surf, const RectangleStruct& vb,
			bool buildShards)
		{
			FreeSnapshot();

			if (!surf || vb.Width <= 0 || vb.Height <= 0)
				return;

			WORD* base = static_cast<WORD*>(surf->Lock(vb.X, vb.Y));
			if (!base)
				return; // 锁定失败 → 本次不冻结（安全跳过）

			const int pitchW = surf->GetPitch() / static_cast<int>(sizeof(WORD));

			const size_t count = static_cast<size_t>(vb.Width) * vb.Height;
			s_snap = new (std::nothrow) WORD[count];
			if (buildShards)
				s_shardId = new (std::nothrow) BYTE[count];

			if (s_snap && (!buildShards || s_shardId))
			{
				s_snapW = vb.Width;
				s_snapH = vb.Height;
				for (int y = 0; y < vb.Height; ++y)
				{
					memcpy(s_snap + static_cast<size_t>(y) * vb.Width,
						base + static_cast<size_t>(y) * pitchW,
						static_cast<size_t>(vb.Width) * sizeof(WORD));
				}
				if (buildShards && s_shardId)
					BuildShards(vb.Width, vb.Height);
			}

			surf->Unlock();
		}

		// -------------------------------------------------------------------
		// 类型 3：把整张快照原样写回指挥区 → 视觉上"冻结"（游戏仍在跑，但画面不变）。
		//   必须在 Lock 与 Unlock 之间调用。
		// -------------------------------------------------------------------
		static void WriteBackSnapshot(WORD* base, int pitchW, const RectangleStruct& vb)
		{
			if (!base || !s_snap)
				return;

			const int w = (s_snapW < vb.Width) ? s_snapW : vb.Width;
			const int h = (s_snapH < vb.Height) ? s_snapH : vb.Height;

			for (int y = 0; y < h; ++y)
			{
				memcpy(base + static_cast<size_t>(y) * pitchW,
					s_snap + static_cast<size_t>(y) * s_snapW,
					static_cast<size_t>(w) * sizeof(WORD));
			}
		}

		// -------------------------------------------------------------------
		// 类型 3 第二步：破碎。把快照切成 cols×rows 个碎块，各自朝远离中心的方向
		//   位移（并带一点下落），缝隙露出先前铺好的黑底 → 画面碎裂感。
		//   sp：破碎进度 0..1。
		// -------------------------------------------------------------------
		// -------------------------------------------------------------------
		// 类型 3 第二步：玻璃碎裂。
		//   每个碎片按"刚体变换"（绕撞击点小幅旋转 + 径向外推 + 轻微下落）
		//   【前向】把快照像素搬到新位置。碎片移开后**原位置不再被覆盖**，
		//   因此缝隙下面露出的就是引擎本帧刚画好的**实时指挥区画面**
		//   （不是黑底、也不是冻结画面）。
		// -------------------------------------------------------------------
		static void DrawGlassShatter(DSurface* surf, const RectangleStruct& vb, float sp)
		{
			if (!surf || !s_snap || !s_shardId)
				return;

			WORD* base = static_cast<WORD*>(surf->Lock(vb.X, vb.Y));
			if (!base)
				return;

			const int pitchW = surf->GetPitch() / static_cast<int>(sizeof(WORD));
			const int w = s_snapW;
			const int h = s_snapH;
			if (w <= 0 || h <= 0)
			{
				surf->Unlock();
				return;
			}

			// 每碎片每帧的变换参数（旋转 cos/sin + 平移），只算 kMaxShards 次
			float cs[kMaxShards];
			float sn[kMaxShards];
			int   ox[kMaxShards];
			int   oy[kMaxShards];

			for (int k = 0; k < kRings; ++k)
			{
				const float ringK = static_cast<float>(k + 1) / kRings; // 越外圈越散
				for (int j = 0; j < kSectors; ++j)
				{
					const int id = k * kSectors + j;
					const float angMid = (s_sectT[j] + s_sectT[j + 1]) * 0.5f;

					// 漂移出画面：sp=1 时位移 ≥ 画面宽+高（已超过矩形对角线）→
					// 无论碎片在哪、朝哪个方向，都必然全部移出画面（＝消失）。
					const float clearDist = static_cast<float>(w + h);
					const float push = sp * clearDist * (0.85f + 0.30f * ringK);
					ox[id] = static_cast<int>(cosf(angMid) * push);
					oy[id] = static_cast<int>(sinf(angMid) * push + sp * clearDist * 0.15f * ringK);

					// 漂移时翻滚；相邻扇区反向 → 裂纹错位，更像玻璃
					const float rot = sp * ((j & 1) ? 1.0f : -1.0f) * (0.20f + 0.60f * ringK);
					cs[id] = cosf(rot);
					sn[id] = sinf(rot);
				}
			}

			for (int y = 0; y < h; ++y)
			{
				const BYTE* idRow = s_shardId + static_cast<size_t>(y) * w;
				const WORD* sRow = s_snap + static_cast<size_t>(y) * w;
				const float relY = static_cast<float>(y) - s_cy;

				for (int x = 0; x < w; ++x)
				{
					const int id = idRow[x];
					if (id >= kMaxShards)
						continue; // 无归属像素 → 不画（露出实时指挥区）

					const float relX = static_cast<float>(x) - s_cx;
					const float c = cs[id];
					const float s = sn[id];

					const int dx = s_cx + static_cast<int>(relX * c - relY * s) + ox[id];
					const int dy = s_cy + static_cast<int>(relX * s + relY * c) + oy[id];

					if (dx < 0 || dx >= w || dy < 0 || dy >= h)
						continue;

					base[static_cast<size_t>(dy) * pitchW + dx] = sRow[x];
				}
			}

			surf->Unlock();
		}

		// -------------------------------------------------------------------
		// 类型 4：电视雪花屏。
		//   整块指挥区逐像素换成随机灰度（早期电视无信号时的雪花），
		//   再叠若干条随机横扫线（行不同步感）。
		//   intensity = 0..1：噪点密度（< 1 时底下的实时画面会透出来 → 用于淡入淡出）。
		// -------------------------------------------------------------------
		static void DrawSnow(DSurface* surf, const RectangleStruct& vb, float intensity)
		{
			if (!surf || intensity <= 0.0f)
				return;

			WORD* base = static_cast<WORD*>(surf->Lock(vb.X, vb.Y));
			if (!base)
				return;   // 锁定失败 → 本帧跳过（安全）

			const int pitchW = surf->GetPitch() / static_cast<int>(sizeof(WORD));
			const int w = vb.Width;
			const int h = vb.Height;

			// 灰度表：64 级（用引擎的 RGB→原生色 转换，保证与表面位序一致）
			static WORD s_gray[64];
			static bool s_grayInit = false;
			if (!s_grayInit)
			{
				s_grayInit = true;
				for (int i = 0; i < 64; ++i)
				{
					const int g = i * 4;   // 0,4,8,...,252
					s_gray[i] = static_cast<WORD>(Drawing::RGB_To_Int(g, g, g));
				}
			}

			const unsigned int density =
				static_cast<unsigned int>(intensity * 100.0f + 0.5f);

			for (int y = 0; y < h; ++y)
			{
				WORD* row = base + static_cast<size_t>(y) * pitchW;

				if (density >= 100u)
				{
					// 满强度：整行全噪（最快路径，不做密度判定）
					for (int x = 0; x < w; ++x)
						row[x] = s_gray[(NextRand() >> 8) & 63u];
				}
				else
				{
					// 淡入淡出：按密度决定该像素是否噪化（其余保留实时画面）
					for (int x = 0; x < w; ++x)
					{
						const unsigned int r = NextRand();
						if ((r % 100u) < density)
							row[x] = s_gray[(r >> 8) & 63u];
					}
				}
			}

			// 随机横扫线：亮 / 暗整行 —— 老电视"行不同步"的味道
			const int lines = 2 + static_cast<int>(intensity * 5.0f);
			for (int i = 0; i < lines; ++i)
			{
				if (h <= 0)
					break;

				const int y0 = static_cast<int>(NextRand() % static_cast<unsigned int>(h));
				const int lh = 1 + static_cast<int>(NextRand() % 3u);
				const bool bright = (NextRand() & 1u) != 0;
				const WORD v = bright ? s_gray[63] : s_gray[6];

				for (int y = y0; y < y0 + lh && y < h; ++y)
				{
					WORD* row = base + static_cast<size_t>(y) * pitchW;
					for (int x = 0; x < w; ++x)
						row[x] = v;
				}
			}

			surf->Unlock();
		}


		// -------------------------------------------------------------------
		// 类型 6：信号干扰 / 故障画面。
		//   ① 随机若干条【横向撕裂带】：对整条带做左右错位（原地搬移，空出的
		//      部分保留原像素 → 形成撕裂拖影）；
		//   ② 随机若干条【亮 / 暗扫描线】（信号同步丢失感）。
		//   intensity = 0..1 控制条数与错位幅度。
		// -------------------------------------------------------------------
		static void DrawGlitch(DSurface* surf, const RectangleStruct& vb, float intensity)
		{
			if (!surf || intensity <= 0.0f)
				return;

			WORD* base = static_cast<WORD*>(surf->Lock(vb.X, vb.Y));
			if (!base)
				return;

			const int pitchW = surf->GetPitch() / static_cast<int>(sizeof(WORD));
			const int w = vb.Width;
			const int h = vb.Height;
			if (w <= 4 || h <= 4)
			{
				surf->Unlock();
				return;
			}

			// ---- ① 横向撕裂带 ----
			int bands = 2 + static_cast<int>(intensity * GlitchMaxBands);
			if (bands > GlitchMaxBands) bands = GlitchMaxBands;

			const int maxShift = w / 6;
			const int maxBandH = (h / 10) + 2;

			for (int i = 0; i < bands; ++i)
			{
				const int y0 = static_cast<int>(NextRand() % static_cast<unsigned int>(h));
				int bh = 1 + static_cast<int>(NextRand() % static_cast<unsigned int>(maxBandH));
				if (y0 + bh > h) bh = h - y0;
				if (bh <= 0)
					continue;

				// 左右错位量：±maxShift（0 无意义 → 至少错 1 像素）
				int dx = static_cast<int>(
					NextRand() % static_cast<unsigned int>(maxShift * 2 + 1)) - maxShift;
				if (dx == 0) dx = 1;

				for (int y = y0; y < y0 + bh; ++y)
				{
					WORD* row = base + static_cast<size_t>(y) * pitchW;

					if (dx > 0)
					{
						// 向右搬：从右往左写，避免覆盖尚未读取的源像素
						for (int x = w - 1; x >= dx; --x)
							row[x] = row[x - dx];
					}
					else
					{
						// 向左搬：从左往右写
						const int d = -dx;
						for (int x = 0; x < w - d; ++x)
							row[x] = row[x + d];
					}
				}
			}

			// ---- ② 亮 / 暗扫描线 ----
			const int lines = 1 + static_cast<int>(intensity * 4.0f);
			for (int i = 0; i < lines; ++i)
			{
				const int y0 = static_cast<int>(NextRand() % static_cast<unsigned int>(h));
				int lh = 1 + static_cast<int>(NextRand() % 2u);
				if (y0 + lh > h) lh = h - y0;
				if (lh <= 0)
					continue;

				const bool bright = (NextRand() & 1u) != 0;
				const WORD v = bright
					? static_cast<WORD>(Drawing::RGB_To_Int(255, 255, 255))
					: static_cast<WORD>(Drawing::RGB_To_Int(0, 0, 0));

				for (int y = y0; y < y0 + lh; ++y)
				{
					WORD* row = base + static_cast<size_t>(y) * pitchW;
					for (int x = 0; x < w; ++x)
						row[x] = v;
				}
			}

			surf->Unlock();
		}

		// -------------------------------------------------------------------
		// 类型 7：整屏逐渐变白然后消失（白场淡出转场）。
		//   作用在【实时画面】上（不冻结、不快照）：随进度 p 把每个像素按比例向
		//   白色混合，p=0 时原样、p=1 时全白（旧画面被白场彻底盖掉＝"消失"）。
		//   用 SmoothStep 让淡入更柔和。
		// -------------------------------------------------------------------
		static void DrawWhiteOut(DSurface* surf, const RectangleStruct& vb, float p)
		{
			if (!surf || p <= 0.0f)
				return;
			if (p > 1.0f)
				p = 1.0f;

			const float m = SmoothStep(p); // 0..1 向白色混合的比例

			WORD* base = static_cast<WORD*>(surf->Lock(vb.X, vb.Y));
			if (!base)
				return;

			const int pitchW = surf->GetPitch() / static_cast<int>(sizeof(WORD));
			const int w = vb.Width;
			const int h = vb.Height;
			if (w <= 0 || h <= 0)
			{
				surf->Unlock();
				return;
			}

			for (int y = 0; y < h; ++y)
			{
				WORD* row = base + static_cast<size_t>(y) * pitchW;
				for (int x = 0; x < w; ++x)
				{
					WORD px = row[x];
					const int cr = (px >> 11) & 0x1F;
					const int cg = (px >> 5) & 0x3F;
					const int cb = px & 0x1F;
					// 向白色 (31,63,31) 插值混合
					const int nr = static_cast<int>(cr + (31 - cr) * m + 0.5f);
					const int ng = static_cast<int>(cg + (63 - cg) * m + 0.5f);
					const int nb = static_cast<int>(cb + (31 - cb) * m + 0.5f);
					row[x] = static_cast<WORD>(((nr & 0x1F) << 11) | ((ng & 0x3F) << 5) | (nb & 0x1F));
				}
			}

			surf->Unlock();
		}

		// -------------------------------------------------------------------
		// 类型 8：闪电闪烁 / 闪光（不画闪电，只模拟强光闪）。
		//   作用在【实时画面】上（不冻结、不快照）：随进度 p 出现【一次】急促的全屏
		//   亮闪（逐像素向白色混合），像闪电照亮画面又瞬间熄灭。
		//   亮闪包络 FlashEnv(p) 为单次不对称脉冲（attack 快、decay 慢 → 快亮慢灭）。
		// -------------------------------------------------------------------
		static float FlashEnv(float p)
		{
			// 单次闪电：中心 c=0.45；attack 窄（快入）、decay 宽（慢出）—— 不对称的"快亮慢灭"
			static const float c = 0.45f;
			static const float wa = 0.022f; // 快入：attack 很窄 → 瞬间打亮
			static const float wd = 0.11f;  // 慢出：decay 宽 → 缓缓熄灭（带余辉）
			const float d = (p < c) ? ((c - p) / wa) : ((p - c) / wd);
			return expf(-d * d); // 0..1
		}

		static void DrawFlash(DSurface* surf, const RectangleStruct& vb, float p)
		{
			if (!surf)
				return;

			const float f = FlashEnv(p);
			if (f <= 0.0f)
				return; // 非闪光帧：原样显示实时画面

			WORD* base = static_cast<WORD*>(surf->Lock(vb.X, vb.Y));
			if (!base)
				return;

			const int pitchW = surf->GetPitch() / static_cast<int>(sizeof(WORD));
			const int w = vb.Width;
			const int h = vb.Height;
			if (w <= 0 || h <= 0)
			{
				surf->Unlock();
				return;
			}

			for (int y = 0; y < h; ++y)
			{
				WORD* row = base + static_cast<size_t>(y) * pitchW;
				for (int x = 0; x < w; ++x)
				{
					WORD px = row[x];
					const int cr = (px >> 11) & 0x1F;
					const int cg = (px >> 5) & 0x3F;
					const int cb = px & 0x1F;
					// 向白色混合，峰值（f=1）＝全白闪光
					const int nr = static_cast<int>(cr + (31 - cr) * f + 0.5f);
					const int ng = static_cast<int>(cg + (63 - cg) * f + 0.5f);
					const int nb = static_cast<int>(cb + (31 - cb) * f + 0.5f);
					row[x] = static_cast<WORD>(((nr & 0x1F) << 11) | ((ng & 0x3F) << 5) | (nb & 0x1F));
				}
			}

			surf->Unlock();
		}

		bool IsEnabled()
		{
			return s_active;
		}
		void HandleAction(TActionClass* pAction)
		{
			if (!pAction)
				return;

			// 参数位只有一位：P1（LoadFromINI 时被写入 Value2）＝ 转场类型
			int type = static_cast<int>(pAction->Value2);
			if (type < Type_Fade || type > Type_Flash)
				type = Type_Fade;

			s_type = type;
			s_total = GetDuration(type);
			s_elapsed = 0;
			s_active = true;
			s_captured = false; // 类型 3（碎裂）/ 5（掉落）在首帧渲染时捕获快照
			FreeSnapshot();     // 丢弃上一轮残留

			// 类型 3 的碎裂音效：启动时解析一次（缓存索引），等真正裂开那一刻再播
			s_shatterSndPlayed = false;
			if (type == Type_Shatter)
				ResolveShatterSound();

			FS_LOG("[FallingStars] Transitions: 启动转场 类型=%d 时长=%d 帧(约%.1f秒)\n",
				type, s_total, s_total / 60.0);
		}

		void RenderAll()
		{
			if (!s_active)
				return;

			DSurface* surf = DSurface::Composite;
			if (!surf)
				return;

			const RectangleStruct& vb = DSurface::ViewBounds;
			if (vb.Width <= 0 || vb.Height <= 0)
				return;

			// 类型 3（玻璃碎裂）/ 5（整屏旋转坠落）：首帧捕获"开启前"的指挥区画面
			//   类型 3 额外要逐像素碎片归属；类型 5 仅用整块快照（不额外算几何）。
			if ((s_type == Type_Shatter || s_type == Type_Drop) && !s_captured)
			{
				CaptureSnapshot(surf, vb, s_type == Type_Shatter);
				s_captured = true;
			}

			++s_elapsed;
			if (s_elapsed > s_total)
			{
				s_active = false;
				FreeSnapshot();
				FS_LOG("[FallingStars] Transitions: 转场结束\n");
				return;
			}

			const float p = static_cast<float>(s_elapsed) / static_cast<float>(s_total); // 0..1

			switch (s_type)
			{
			case Type_Fade: // 1 渐隐渐显：透明度 0→100→0
			{
				float t = (p < 0.5f) ? (p * 2.0f) : (1.0f - (p - 0.5f) * 2.0f);
				t = SmoothStep(t);
				int op = static_cast<int>(t * 100.0f + 0.5f);
				if (op <= 0) return;
				if (op > 100) op = 100;

				ColorStruct black { 0, 0, 0 };
				RectangleStruct r = vb;
				surf->FillRectTrans(&r, &black, op);
				break;
			}
			case Type_VerticalCover: // 2 从上到下覆盖，再从上到下复原
			{
				int y, h;
				if (p < 0.5f)
				{
					const float c = SmoothStep(p * 2.0f);       // 0→1：从顶部向下覆盖
					h = static_cast<int>(vb.Height * c + 0.5f);
					y = vb.Y;
				}
				else
				{
					const float r2 = SmoothStep((p - 0.5f) * 2.0f); // 0→1：从顶部向下复原
					const int cut = static_cast<int>(vb.Height * r2 + 0.5f);
					y = vb.Y + cut;
					h = vb.Height - cut;
				}
				if (h <= 0) return;
				RectangleStruct r { vb.X, y, vb.Width, h };
				surf->FillRect(&r, COLOR_BLACK);
				break;
			}
			case Type_Shatter: // 3 冻结 → 玻璃碎裂（缝隙露出实时画面）
			{
				if (!s_snap)
					return; // 快照失败：安全空转

				// 时序：前段"玻璃"完整覆盖（＝画面冻结）；最后 1 秒（ShatterDriftFrames
				// 帧）碎片漂移出画面消失。总时长不足 1 秒时整段都在漂移（无冻结段）。
				// ★ 加速度：进度 = t^ShatterDriftAccel（默认 2 → 匀加速）。碎片从
				//   **速度 0** 起步、越到后面越猛（末帧速度 = 匀速时的 2 倍），
				//   并在最后一帧正好到达"全出界"位移 —— 爆发张力更强。
				const int driftFrames = (s_total > ShatterDriftFrames) ? ShatterDriftFrames : s_total;
				const int driftStart = s_total - driftFrames;
				float sp = 0.0f;
				if (driftFrames > 0 && s_elapsed > driftStart)
				{
					float t = static_cast<float>(s_elapsed - driftStart) / static_cast<float>(driftFrames);
					if (t > 1.0f) t = 1.0f;
					sp = powf(t, ShatterDriftAccel); // 速度从 0 起（匀加速）
				}

				if (sp <= 0.0f)
				{
					// 未碎：把快照原样写回 → 盖住实时画面，视觉上"冻结"
					WORD* base = static_cast<WORD*>(surf->Lock(vb.X, vb.Y));
					if (!base)
						return;
					const int pitchW = surf->GetPitch() / static_cast<int>(sizeof(WORD));
					WriteBackSnapshot(base, pitchW, vb);
					surf->Unlock();
				}
				else
				{
					// 刚裂开的那一帧：播玻璃碎裂音效（整个转场只播一次；
					// 索引无效 = 名字没注册 → 不播，绝不越界）
					if (!s_shatterSndPlayed)
					{
						s_shatterSndPlayed = true;
						if (s_shatterSnd >= 0)
							VocClass::PlayGlobal(s_shatterSnd, 0x2000, 1.0f);
					}

					// 碎裂：碎片前向搬到新位置，未覆盖处保留引擎本帧的实时画面
					DrawGlassShatter(surf, vb, sp);
				}
				break;
			}
			case Type_Snow: // 4 电视雪花屏（逐像素随机噪点 + 横扫线）
			{
				DrawSnow(surf, vb, NoiseEnvelope(p));
				break;
			}
			case Type_Drop: // 5 冻结 → 整屏绕中心顺时针旋转 + 下移坠落
			{
				if (!s_snap)
					return; // 快照失败：安全空转

				// 整段都在旋转坠落：p=0（首帧）时画面原样（＝冻结），
				// p=1 时整屏已完全出界（＝消失）。旋转/平移由同一 te = p^RotateDropAccel
				// 同步驱动（保证是同一个刚体）；默认 60 帧 = 1 秒内完成，
				// RotateDropAccel=2.0 → 旋转/坠落速度从 0 起、末段最快（旋转明显加快）。
				DrawRotateDrop(surf, vb, p);
				break;
			}
			case Type_Glitch: // 6 信号干扰（横向撕裂带 + 亮/暗扫描线）
			{
				// 强度再加一点随机抖动 → 更像"信号不稳"
				const float k = NoiseEnvelope(p);
				const float jitter =
					0.75f + 0.25f * (static_cast<float>(NextRand() & 0xFFu) / 255.0f);
				DrawGlitch(surf, vb, Clamp01(k * jitter));
				break;
			}
			case Type_WhiteOut: // 7 整屏逐渐变白然后消失（白场淡出，作用在实时画面）
			{
				// 全白后保留 1 秒（60 帧）：前段淡入白场，末 60 帧保持全白再结束
				const int holdFrames = 60;
				const int fadeFrames = (s_total > holdFrames) ? (s_total - holdFrames) : s_total;
				const float pw = (s_elapsed < fadeFrames)
					? (static_cast<float>(s_elapsed) / static_cast<float>(fadeFrames))
					: 1.0f;
				DrawWhiteOut(surf, vb, pw);
				break;
			}
			case Type_Flash: // 8 闪电闪烁 / 闪光（不画闪电，只模拟强光闪，作用在实时画面）
			{
				DrawFlash(surf, vb, p);
				break;
			}
			default:
				break;
			}
		}

		void ClearAll()
		{
			if (s_active)
			{
				FS_LOG("[FallingStars] Transitions: 场景清空 → 立即结束转场\n");
			}
			s_active = false;
			s_elapsed = 0;
			s_total = 0;
			s_type = Type_Fade;
			s_shatterSndPlayed = false;
			FreeSnapshot();
		}
	}
}

// ---------------------------------------------------------------------------
// 模块注册（Core/Module.h）
//
// 场景切换时由 ModuleRegistry 统一调用；本模块不再需要 UnitCounter 代为
// 转发 ClearAll/LoadFromINI —— 那正是此前 UnitCounter 越堆越大的来源。
// ---------------------------------------------------------------------------
class TransitionsModule final : public FS::IModule
{
public:
	static TransitionsModule& Instance()
	{
		static TransitionsModule instance;
		return instance;
	}

	const char* Name() const override { return "Transitions"; }

	void OnScenarioClear() override
	{
		FS::Transitions::ClearAll();
	}
};

REGISTER_MODULE(TransitionsModule)

