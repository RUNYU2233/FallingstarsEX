# -*- coding: utf-8 -*-
"""
validate_text_effects.py —— 离线复算「彩色字幕」的 INI 解析结果。

用途
----
FallingStars.dll 里字幕效果的读取逻辑（src/Misc/ColoredSubtitle.cpp）
无法在游戏外直接观察。本脚本按【完全相同的规则】重放一遍：

    路径 A（旧，兼容）：[TextEffects] 的 TextComein + 序号=效果名 → 读同名效果段
    路径 B（新增）    ：[TextEffectDefs]（或 GBK 的 [文本效果]）
                        数字键 = 内联定义：序号=名字[,R,G,B[,Blinking[,Comein]]]
                        非数字键 = 全局动画参数

并打印每个序号最终落定的颜色/闪烁/出场，以及动画参数的最终值。
用来回答两个问题：① 我的配置写对了吗？② 改完到底哪个值会生效？

用法
----
    python tools/validate_text_effects.py                     # 自动找 rulesmd.ini / rules.ini
    python tools/validate_text_effects.py rulesmo.ini
    python tools/validate_text_effects.py rulesmo.ini --selftest

退出码：0 = 解析正常；2 = 发现越界值（已被 clamp，但值得提醒）。
"""

from __future__ import print_function
import os
import sys

# ── 与 C++ 侧一致的默认值（AnimCfg）────────────────────────────────────
ANIM_DEFAULTS = {
    'BlinkPeriod': 24,
    'DecodeFrames': 30,
    'TypeSpeed': 1,
    'FadeIn': 12,
    'FadeOut': 12,
    'TTL': 0,
    'UpDownDrop': 18,
    'UpDownLine': 18,
    'UpDownFadeIn': 10,
    'UpDownOutFrames': 8,
    'LeaveStep': 3,
    'LineHeight': 20,
}

# 与 SanitizeAnim() 一致的夹取区间
ANIM_LIMITS = {
    'BlinkPeriod': (1, 3600),
    'DecodeFrames': (1, 3600),
    'TypeSpeed': (1, 240),
    'FadeIn': (1, 3600),
    'FadeOut': (1, 3600),
    'TTL': (0, 36000),
    'UpDownDrop': (0, 400),
    'UpDownLine': (0, 400),
    'UpDownFadeIn': (1, 3600),
    'UpDownOutFrames': (1, 240),
    'LeaveStep': (0, 120),
    'LineHeight': (8, 200),
}

COMEIN = {'none': 0, 'fading': 1, 'uptodown': 2, 'random': 3}
COMEIN_NAME = {0: 'None', 1: 'Fading', 2: 'UpToDown', 3: 'Random'}

SEC_ASCII = 'TextEffectDefs'
SEC_GBK = u'文本效果'          # 真实 INI 里是 GBK 字节；解码后即此串

warnings = []


# ── 基础读取 ────────────────────────────────────────────────────────────
def read_text(path):
    raw = open(path, 'rb').read()
    for enc in ('utf-8-sig', 'gbk', 'latin-1'):
        try:
            return raw.decode(enc), enc
        except Exception:
            continue
    return raw.decode('latin-1'), 'latin-1'


def parse_ini(text):
    """段名 -> [(键, 值), ...]；保留重复键（后者覆盖前者）。"""
    sec = None
    d = {}
    for ln in text.splitlines():
        s = ln.strip()
        if not s or s.startswith(';'):
            continue
        if s.startswith('[') and s.endswith(']'):
            sec = s[1:-1].strip()
            d.setdefault(sec, [])
        elif sec is not None and '=' in s:
            k, v = s.split('=', 1)
            d[sec].append((k.strip(), v.strip()))
    return d


def get_str(d, sec, key, default=''):
    if sec not in d:
        return default
    val = default
    lk = key.lower()
    for k, v in d[sec]:
        if k.lower() == lk:
            val = v
    return val


def get_int(d, sec, key, default=0):
    s = get_str(d, sec, key, None)
    if s is None:
        return default
    try:
        return int(s.split(';')[0].strip() or default)
    except Exception:
        return default


def get_bool(d, sec, key, default=False):
    s = get_str(d, sec, key, None)
    if s is None:
        return default
    s = s.split(';')[0].strip().lower()
    if s in ('yes', 'true', '1', '-1'):
        return True
    if s in ('no', 'false', '0', ''):
        return False
    return default


def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def parse_comein(s):
    # 与 C++ 的 CleanToken + ParseTextComein 一致：先剥行内注释再比较
    return COMEIN.get((s or '').split(';')[0].strip().lower(), 0)


def split_comma(val, max_n=6):
    """按 ',' 切分；';' 起视为行内注释终止（与 C++ SplitComma 一致）。"""
    out = []
    for _ in range(max_n):
        while val[:1] in (' ', '\t'):
            val = val[1:]
        w = 0
        while w < len(val) and val[w] not in (',', ';'):
            w += 1
        out.append(val[:w].strip())
        if w < len(val) and val[w] == ',':
            val = val[w + 1:]
            continue
        break
    return out


def parse_rgb(s):
    """'R,G,B' → (r,g,b)，缺失分量回 255；越界 clamp 并记警告。"""
    parts = [p.strip() for p in s.split(',')]
    vals = [255, 255, 255]
    for i in range(min(3, len(parts))):
        try:
            vals[i] = int(parts[i].split(';')[0].strip())
        except Exception:
            vals[i] = 255
    out = []
    for i, v in enumerate(vals):
        c = clamp(v, 0, 255)
        if c != v:
            warnings.append('RGB 分量越界 %d → clamp 为 %d' % (v, c))
        out.append(c)
    return tuple(out)


# ── 与 DLL 同构的解析 ───────────────────────────────────────────────────
def load_one(ini_path):
    text, enc = read_text(ini_path)
    d = parse_ini(text)

    effects = {}       # num -> dict
    origin = {}        # num -> 来源说明
    global_comein = 0
    anim = dict(ANIM_DEFAULTS)
    has_new_sec = (SEC_ASCII in d) or (SEC_GBK in d)
    new_global = False

    # ── 路径 A ──
    if not new_global:
        global_comein = parse_comein(get_str(d, 'TextEffects', 'TextComein', 'None'))
    if 'TextEffects' in d:
        for key, val in d['TextEffects']:
            if key.lower() == 'textcomein':
                continue
            # ★ 与 C++ CleanToken 一致：注册行带行内注释时取 ';' 之前的部分
            name = val.split(';')[0].strip()
            if not name:
                continue
            try:
                num = int(key)
            except Exception:
                continue
            if num < 1:
                continue
            rgb = parse_rgb(get_str(d, name, 'TextColourRGB', '255,255,255'))
            effects[num] = {
                'name': name,
                'rgb': rgb,
                'blink': get_bool(d, name, 'TextBlinking', False),
                'comein': parse_comein(get_str(d, name, 'TextComein', 'None')),
            }
            origin[num] = 'A: [TextEffects] %s → [%s]' % (key, name)

    # ── 路径 B ──
    sec = SEC_ASCII if SEC_ASCII in d else (SEC_GBK if SEC_GBK in d else None)
    if sec:
        for k, v in list(anim.items()):
            anim[k] = get_int(d, sec, k, anim[k])

        nb = get_str(d, sec, 'TextComein', '')
        if nb:
            global_comein = parse_comein(nb)
            new_global = True

        for key, val in d[sec]:
            try:
                num = int(key)
            except Exception:
                continue
            if num < 1:
                continue
            seg = split_comma(val)
            if not seg or not seg[0]:
                continue
            name = seg[0]
            base_rgb = parse_rgb(get_str(d, name, 'TextColourRGB', '255,255,255'))
            e = {
                'name': name,
                'rgb': base_rgb,
                'blink': get_bool(d, name, 'TextBlinking', False),
                'comein': parse_comein(get_str(d, name, 'TextComein', 'None')),
            }
            src = ['B: [%s] %s' % (sec, key)]
            if len(seg) >= 4 and seg[1]:
                e['rgb'] = parse_rgb('%s,%s,%s' % (seg[1], seg[2], seg[3]))
                src.append('内联RGB')
            if len(seg) >= 5 and seg[4]:
                e['blink'] = seg[4].strip().lower() in ('yes', 'true', '1', '-1')
                src.append('内联Blink')
            if len(seg) >= 6 and seg[5]:
                e['comein'] = parse_comein(seg[5])
                src.append('内联Comein')
            effects[num] = e
            origin[num] = ' + '.join(src)

    for k, (lo, hi) in ANIM_LIMITS.items():
        c = clamp(anim[k], lo, hi)
        if c != anim[k]:
            warnings.append('动画参数 %s=%d 越界 → clamp 为 %d' % (k, anim[k], c))
            anim[k] = c

    return {
        'path': ini_path, 'enc': enc, 'effects': effects, 'origin': origin,
        'global_comein': global_comein, 'anim': anim, 'has_new_sec': has_new_sec,
        'has_old_sec': 'TextEffects' in d,
    }


def report(r):
    print('文件 : %s (%s)' % (r['path'], r['enc']))
    print('段   : [TextEffects]=%s  [文本效果]=%s' % (
        '有' if r['has_old_sec'] else '无', '有' if r['has_new_sec'] else '无'))
    print('全局 TextComein : %s' % COMEIN_NAME[r['global_comein']])
    print()
    print('序号  名称              颜色RGB        闪烁  出场        来源')
    print('----  ----------------  -------------  ----  ----------  --------------------------')
    for num in sorted(r['effects']):
        e = r['effects'][num]
        print('%-4d  %-16s  %3d,%3d,%3d    %-4s  %-10s  %s' % (
            num, e['name'], e['rgb'][0], e['rgb'][1], e['rgb'][2],
            'yes' if e['blink'] else 'no', COMEIN_NAME[e['comein']], r['origin'][num]))
    print()
    print('动画参数：')
    for k in ('BlinkPeriod', 'DecodeFrames', 'TypeSpeed', 'FadeIn', 'FadeOut', 'TTL',
              'UpDownDrop', 'UpDownLine', 'UpDownFadeIn', 'UpDownOutFrames',
              'LeaveStep', 'LineHeight'):
        d = ANIM_DEFAULTS[k]
        mark = '' if r['anim'][k] == d else '   ← 非默认（原 %d）' % d
        print('  %-16s = %-6d%s' % (k, r['anim'][k], mark))


# ── 自检：边界用例 ──────────────────────────────────────────────────────
SELFTEST = u"""
[TextEffects]
1=Legacy
TextComein=Fading

[Legacy]
TextColourRGB=10,20,30
TextBlinking=yes
TextComein=Random

[TextEffectDefs]
TextComein=UpToDown
BlinkPeriod=0
DecodeFrames=-5
LineHeight=2
2=InlineFull,200,100,50,yes,Random
3=InlineRgbOnly,9,9,9
4=NameOnly
5=OnlyName,300,-20,999
0=ShouldBeSkipped
abc=NotANumberKey
6=WithComment,1,2,3,no,UpToDown ; 行内注释
"""


def selftest():
    print('=' * 78)
    print('自检：边界用例')
    print('=' * 78)
    d = parse_ini(SELFTEST)
    tmp = '_selftest_text_effects.ini'
    open(tmp, 'wb').write(SELFTEST.encode('utf-8-sig'))
    r = load_one(tmp)
    report(r)

    e = r['effects']
    checks = []
    checks.append(('#1 旧路径生效', e.get(1, {}).get('rgb') == (10, 20, 30)))
    checks.append(('#1 旧段 Comein', e.get(1, {}).get('comein') == 3))
    checks.append(('#2 内联全字段', e.get(2, {}).get('rgb') == (200, 100, 50)
                   and e.get(2, {}).get('comein') == 3 and e.get(2, {}).get('blink')))
    checks.append(('#3 只写 RGB → 其余回落段(默认白闪 no)', e.get(3, {}).get('rgb') == (9, 9, 9)
                   and e.get(3, {}).get('comein') == 0))
    checks.append(('#4 只写名字 → 全回落', e.get(4, {}).get('rgb') == (255, 255, 255)))
    checks.append(('#5 RGB 越界被 clamp', e.get(5, {}).get('rgb') == (255, 0, 255)))
    checks.append(('0 / 非数字键被跳过', 0 not in e))
    checks.append(('#6 行内注释不污染 Comein', e.get(6, {}).get('comein') == 2))
    checks.append(('全局 Comein 新节优先', r['global_comein'] == 2))
    checks.append(('BlinkPeriod=0 → 夹到 1', r['anim']['BlinkPeriod'] == 1))
    checks.append(('DecodeFrames=-5 → 夹到 1', r['anim']['DecodeFrames'] == 1))
    checks.append(('LineHeight=2 → 夹到 8', r['anim']['LineHeight'] == 8))
    print()
    ok = 0
    for name, cond in checks:
        print('  [%s] %s' % ('PASS' if cond else 'FAIL', name))
        ok += 1 if cond else 0
    print('\n自检 %d/%d 通过' % (ok, len(checks)))
    try:
        os.remove(tmp)
    except Exception:
        pass
    return ok == len(checks)


def find_default():
    for n in ('rulesmo.ini', 'rulesmd.ini', 'rules.ini'):
        if os.path.exists(n):
            return n
    return None


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    do_selftest = '--selftest' in sys.argv
    if do_selftest:
        ok = selftest()
        print()
        if not args and not find_default():
            return 0 if ok else 2

    path = args[0] if args else find_default()
    if not path:
        print('找不到 rules 文件；请显式传入路径。')
        return 1
    if not os.path.exists(path):
        print('文件不存在：%s' % path)
        return 1

    r = load_one(path)
    report(r)
    if warnings:
        print('\n警告：')
        for w in sorted(set(warnings)):
            print('  · ' + w)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
