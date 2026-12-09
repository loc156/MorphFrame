# ===========================================================================
# expand-case.py —— case-fourier-square.xmfscene 的一次性展开器（**不是 x 层**）
# ===========================================================================
# 只做三件事，够把这份案例变成能跑的 .mfscene：
#   let → 文本内联；fn → 参数代入 + 内联；repeat → 按 index 展开。
# 它**没有**：词法/语法错误定位、类型检查、名字捕获处理、canonical printer、
# 源映射、.mfscene 扩展名闸门。所以它不能当 x 层的实现；只用于证明案例的
# v1 侧能链接、能出图（见 README「验证」）。
# 用法：在 projects\MorphFrame 下 `python design\x-layer\expand-case.py`。
# ===========================================================================

import re
import sys

SRC = r"design\x-layer\case-fourier-square.xmfscene"
DST = r"design\x-layer\case-fourier-square.desugared.mfscene"

with open(SRC, "r", encoding="utf-8") as f:
    lines = f.read().splitlines()

lets = {}      # name -> (text, is_table)
fns = {}       # name -> (params, body)
out_header = []

def strip_comment(s):
    # conservative: find # outside a string
    in_str = False
    esc = False
    for i, ch in enumerate(s):
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
        else:
            if ch == '"':
                in_str = True
            elif ch == "#":
                return s[:i]
    return s

def count_braces(s):
    depth = 0
    in_str = False
    esc = False
    for ch in s:
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
        else:
            if ch == '"':
                in_str = True
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
    return depth

def split_code_comment(s):
    in_str = False
    esc = False
    for i, ch in enumerate(s):
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
        else:
            if ch == '"':
                in_str = True
            elif ch == "#":
                return s[:i], s[i:]
    return s, ""

def split_top(s, sep=","):
    parts = []
    depth = 0
    in_str = False
    esc = False
    start = 0
    for i, ch in enumerate(s):
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
        else:
            if ch == '"':
                in_str = True
            elif ch in "([{":
                depth += 1
            elif ch in ")]}":
                depth -= 1
            elif ch == sep and depth == 0:
                parts.append(s[start:i].strip())
                start = i + 1
    parts.append(s[start:].strip())
    return [p for p in parts if p != ""]

def find_matching_brace(lines, start):
    depth = 0
    for j in range(start, len(lines)):
        code = strip_comment(lines[j])
        depth += count_braces(code)
        if depth == 0:
            return j
    raise RuntimeError("unbalanced repeat block at line %d" % (start + 1))

def eval_count(text):
    # only numbers / let constants
    t = text.strip()
    for _ in range(20):
        for name, (value, is_table) in lets.items():
            if is_table:
                continue
            t = subst_ident(t, name, "(" + value + ")")
    try:
        return int(eval(t, {"__builtins__": {}}, {}))
    except Exception as e:
        raise RuntimeError("repeat count is not a constant: %r (%s)" % (text, e))

def subst_ident(text, name, value):
    return re.sub(r"(?<![A-Za-z0-9_])" + re.escape(name) + r"(?![A-Za-z0-9_])", value, text)

# ---- collect top-level let / fn ----
def is_top_level(line):
    return line == line.lstrip()

body_lines = []
for line in lines:
    s = line.strip()
    if s.startswith("let "):
        m = re.match(r"let\s+([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.*)$", s)
        if not m:
            raise RuntimeError("bad let: " + s)
        name, value = m.group(1), m.group(2).strip()
        lets[name] = (value, value.startswith("{"))
        continue
    if s.startswith("fn "):
        m = re.match(r"fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\((.*?)\)\s*=\s*(.*)$", s)
        if not m:
            raise RuntimeError("bad fn: " + s)
        name = m.group(1)
        params = [p.strip() for p in m.group(2).split(",") if p.strip()]
        fns[name] = (params, m.group(3).strip())
        continue
    body_lines.append(line)

# ---- repeat expansion (recursive, any indentation) ----
def expand_repeats(lines):
    out = []
    i = 0
    while i < len(lines):
        s = lines[i].strip()
        if s.startswith("repeat ") and s.endswith("{"):
            header = s[:-1].strip()
            end = find_matching_brace(lines, i)
            body = lines[i + 1:end]
            m = re.match(r"repeat\s+\[(.*?)\]\s+as\s+([A-Za-z_][A-Za-z0-9_]*)(?:\s*,\s*([A-Za-z_][A-Za-z0-9_]*))?$", header)
            if m:
                items = split_top(m.group(1))
                vname = m.group(2)
                iname = m.group(3)
                iterations = [(v, k) for k, v in enumerate(items)]
            else:
                m = re.match(r"repeat\s+(.+?)\s+as\s+([A-Za-z_][A-Za-z0-9_]*)$", header)
                if not m:
                    raise RuntimeError("bad repeat header: " + header)
                count_text = m.group(1)
                iname = m.group(2)
                vname = None
                n = eval_count(count_text)
                iterations = [(None, k) for k in range(n)]
            for v, k in iterations:
                block = []
                for bl in body:
                    # $index in names first
                    bl2 = bl.replace("$" + iname, str(k))
                    if vname is not None:
                        bl2 = subst_ident(bl2, vname, "(" + v + ")")
                    bl2 = subst_ident(bl2, iname, str(k))
                    block.append(bl2)
                out.extend(expand_repeats(block))
            i = end + 1
            continue
        out.append(lines[i])
        i += 1
    return out

body_lines = expand_repeats(body_lines)

# ---- fn inlining: replace NAME(args) with (body[params:=args]) ----
def find_call_args(text, open_paren):
    depth = 0
    in_str = False
    esc = False
    for i in range(open_paren, len(text)):
        ch = text[i]
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
        else:
            if ch == '"':
                in_str = True
            elif ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
                if depth == 0:
                    return text[open_paren + 1:i], i
    raise RuntimeError("unbalanced call")

def inline_fns_once(text):
    changed = False
    for name, (params, body) in list(fns.items()):
        pat = re.compile(r"(?<![A-Za-z0-9_])" + re.escape(name) + r"\s*\(")
        pos = 0
        while True:
            m = pat.search(text, pos)
            if not m:
                break
            open_paren = m.end() - 1
            args_text, close = find_call_args(text, open_paren)
            args = split_top(args_text) if args_text.strip() else []
            if len(args) != len(params):
                raise RuntimeError("fn %s expects %d args, got %d" % (name, len(params), len(args)))
            repl = body
            for p, a in zip(params, args):
                repl = subst_ident(repl, p, "(" + a + ")")
            text = text[:m.start()] + "(" + repl + ")" + text[close + 1:]
            pos = m.start() + len(repl) + 2
            changed = True
    return text, changed

def inline_fns(text):
    while True:
        text, changed = inline_fns_once(text)
        if not changed:
            return text

# ---- let substitution: tables first (whole value), then scalar ----
def inline_lets(text):
    # table lets: bare identifier -> table text
    for name, (value, is_table) in lets.items():
        if is_table:
            text = subst_ident(text, name, value)
    # scalar lets: iterate to fixpoint (lets may reference lets)
    for _ in range(20):
        changed = False
        for name, (value, is_table) in lets.items():
            if is_table:
                continue
            new = subst_ident(text, name, "(" + value + ")")
            if new != text:
                text = new
                changed = True
        if not changed:
            break
    return text

processed = []
for line in body_lines:
    # skip blank lines left by removed directives
    if line.strip() == "":
        processed.append(line)
        continue
    code, comment = split_code_comment(line)
    try:
        new = inline_fns(code)
        new = inline_lets(new)
    except Exception:
        print("ERROR on line:", line)
        raise
    processed.append(new + comment)

# ---- write ----
header = [
    "# ===========================================================================",
    "# case-fourier-square.desugared.mfscene",
    "# 由 design\\x-layer\\expand-case.py 从 case-fourier-square.xmfscene 展开。",
    "# 这是一次性验证器，不是 x 层：没有错误定位 / 类型检查 / canonical printer；",
    "# 只用于证明本案例的 v1 侧能链接、能出图。格式不保证与将来的 --desugar 逐字相同。",
    "# ===========================================================================",
    "",
]
with open(DST, "w", encoding="utf-8", newline="\n") as f:
    f.write("\n".join(header + processed) + "\n")
print("wrote", DST, len(header) + len(processed), "lines")
