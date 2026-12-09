#pragma once

// ===========================================================================
// frame_pacing.hpp —— 帧节奏样张（内置演示，不参与正常场景加载）
// ===========================================================================
// `--frame-pacing` 用的就是这一段 8 秒样张。它是一个普通的 v1 场景源，
// 和 .mfscene 走同一条解析 / 链接 / 求值管线；以后想搬成场景文件，直接
// 复制 raw string 里的内容即可。
//
// 注意：文件名 / 变量名都按「帧节奏诊断」来取，不要在符号里写别的名字。
// ===========================================================================

namespace mf {

inline constexpr const char* kPacingCard = R"PACING(
# ===========================================================================
# 帧节奏样张：8 秒
# ===========================================================================

global {
  .canvas = (1920, 1080)
  .duration = 8
}

group stage {
  .place.at = (960, 540)

  # 背景光晕：低 alpha 的 accent 径向渐变，缓慢呼吸
  ellipse halo {
    .place.at = (0, -40)
    .place.size = (1400, 760)
    .paint.color = fade(accent, 0.12)
    .paint.color2 = fade(accent, 0)
    .paint.gradient = radial
    .paint.gradientCenter = (0.5, 0.5)
    .paint.gradientRadius = 0.5
    .stack.alpha = { @0 0; @1.2 1 easeOut; @4.6 1; @5.4 0.7; @6.6 1; }
    .stack.z = -3
  }

  text eyebrow {
    .place.at = (0, -390)
    .place.size = (1200, 40)
    .type.font = mono
    .type.fontSize = 22
    .type.align = center
    .type.valign = middle
    .type.anchor = (0.5, 0.5)
    .text = "MORPHFRAME"
    .paint.color = fgDim
    .stack.alpha = { @0.2 0; @0.9 0.8 easeOut; }
  }

  # 四行短笺：逐行淡入 + 上浮
  text line1 {
    .place.at = { @0.5 (0, -200); @1.3 (0, -240) easeOut; }
    .place.size = (1600, 90)
    .type.fontSize = 58
    .type.align = center
    .type.valign = middle
    .type.anchor = (0.5, 0.5)
    .text = "你好！谢谢你的使用。"
    .paint.color = fg
    .stack.alpha = { @0.5 0; @1.3 1 easeOut; }
  }

  text line2 {
    .place.at = { @1.1 (0, -100); @1.9 (0, -140) easeOut; }
    .place.size = (1600, 90)
    .type.fontSize = 58
    .type.align = center
    .type.valign = middle
    .type.anchor = (0.5, 0.5)
    .text = "祝你的世界永远不掉帧。"
    .paint.color = accent
    .stack.alpha = { @1.1 0; @1.9 1 easeOut; }
  }

  text line3 {
    .place.at = { @2.2 (0, 10); @3.0 (0, -30) easeOut; }
    .place.size = (1600, 90)
    .type.fontSize = 58
    .type.align = center
    .type.valign = middle
    .type.anchor = (0.5, 0.5)
    .text = "如果你需要支持了，记得回来看一看，"
    .paint.color = fg
    .stack.alpha = { @2.2 0; @3.0 1 easeOut; }
  }

  text line4 {
    .place.at = { @3.3 (0, 120); @4.1 (0, 80) easeOut; }
    .place.size = (1600, 90)
    .type.fontSize = 58
    .type.align = center
    .type.valign = middle
    .type.anchor = (0.5, 0.5)
    .text = "我永远支持着你。"
    .paint.color = fg
    .stack.alpha = { @3.3 0; @4.1 1 easeOut; }
  }

  # 帧时间轴：虚线轨道 + 匀速移动的小点
  line rail {
    .place.from = (-620, 250)
    .place.to = (620, 250)
    .paint.color = fgDim
    .paint.width = 6
    .paint.dash = (2, 22)
    .paint.cap = round
    .paint.progress = { @1.8 0; @3.0 1 easeOut; }
    .stack.alpha = { @1.8 0; @2.4 0.8 easeOut; }
  }

  text readout {
    .place.at = (-620, 292)
    .place.size = (700, 40)
    .type.font = mono
    .type.fontSize = 24
    .type.align = left
    .type.valign = middle
    .type.anchor = (0, 0.5)
    .text = "60 fps · 0 dropped"
    .paint.color = fgDim
    .stack.alpha = { @2.8 0; @3.6 0.7 easeOut; }
  }

  ellipse dotGlow {
    .place.at = { @4.0 (-620, 250); @7.4 (620, 250) linear; }
    .place.size = (90, 90)
    .paint.color = fade(accent, 0.35)
    .paint.color2 = fade(accent, 0)
    .paint.gradient = radial
    .paint.gradientCenter = (0.5, 0.5)
    .paint.gradientRadius = 0.5
    .stack.alpha = { @3.9 0; @4.2 1; }
    .stack.z = 2
  }

  ellipse dot {
    .place.at = { @4.0 (-620, 250); @7.4 (620, 250) linear; }
    .place.size = (14, 14)
    .paint.color = accent
    .stack.alpha = { @3.9 0; @4.2 1; }
    .stack.z = 3
  }

  ellipse endRing {
    .place.at = (620, 250)
    .place.size = (34, 34)
    .paint.stroke = accent2
    .paint.width = 2
    .stack.alpha = { @7.3 0; @7.6 1 easeOut; }
    .stack.z = 3
  }

  text signature {
    .place.at = (0, 440)
    .place.size = (1200, 40)
    .type.font = mono
    .type.fontSize = 22
    .type.align = center
    .type.valign = middle
    .type.anchor = (0.5, 0.5)
    .text = "— see you at 60 —"
    .paint.color = fgDim
    .stack.alpha = { @4.2 0; @5.0 0.6 easeOut; }
  }
}
)PACING";

}  // namespace mf
