#version 450
// divaft 离线首帧：全屏三角形顶点着色器（脚手架）。
// 语义对齐真实游戏全屏顶点着色器（从 edge_fuzz..vp 反解）：
//   attr0 = (u, v)            屏幕 UV
//   attr1 = (u+dx, v+dy)      attr2 = (u-dx, v-dy)
//   attr3 = (u+dx, v-dy)      attr4 = (u-dx, v+dy)   其中 d = 半像素
// 片元阶段仍是 shader_ps4.farc 里的真实游戏 SPIR-V。
layout(location = 0) out vec4 a0;
layout(location = 1) out vec4 a1;
layout(location = 2) out vec4 a2;
layout(location = 3) out vec4 a3;
layout(location = 4) out vec4 a4;
layout(location = 5) out vec4 a5;
layout(location = 6) out vec4 a6;
layout(location = 7) out vec4 a7;
layout(location = 8) out vec4 a8;
layout(location = 9) out vec4 a9;
layout(location = 10) out vec4 a10;
layout(location = 11) out vec4 a11;
layout(location = 12) out vec4 a12;
layout(location = 13) out vec4 a13;
layout(location = 14) out vec4 a14;
layout(location = 15) out vec4 a15;
layout(location = 16) out vec4 a16;
layout(location = 17) out vec4 a17;
layout(location = 18) out vec4 a18;
layout(location = 19) out vec4 a19;
layout(location = 20) out vec4 a20;
layout(location = 21) out vec4 a21;
layout(location = 22) out vec4 a22;
layout(location = 23) out vec4 a23;
layout(location = 24) out vec4 a24;
layout(location = 25) out vec4 a25;
layout(location = 26) out vec4 a26;
layout(location = 27) out vec4 a27;
layout(location = 28) out vec4 a28;
layout(location = 29) out vec4 a29;
layout(location = 30) out vec4 a30;
layout(location = 31) out vec4 a31;

layout(constant_id = 0) const float TEX_W = 512.0;
layout(constant_id = 1) const float TEX_H = 512.0;

void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
  vec2 uv = p;
  vec2 d = vec2(0.5 / TEX_W, 0.5 / TEX_H);
  a0 = vec4(uv, 0.0, 1.0);
  a1 = vec4(uv + vec2( d.x,  d.y), 0.0, 1.0);
  a2 = vec4(uv + vec2(-d.x, -d.y), 0.0, 1.0);
  a3 = vec4(uv + vec2( d.x, -d.y), 0.0, 1.0);
  a4 = vec4(uv + vec2(-d.x,  d.y), 0.0, 1.0);
  a5 = vec4(uv, 0.0, 1.0);
  a6 = vec4(uv, 0.0, 1.0);
  a7 = vec4(uv, 0.0, 1.0);
  a8 = vec4(uv, 0.0, 1.0);
  a9 = vec4(uv, 0.0, 1.0);
  a10 = vec4(uv, 0.0, 1.0);
  a11 = vec4(uv, 0.0, 1.0);
  a12 = vec4(uv, 0.0, 1.0);
  a13 = vec4(uv, 0.0, 1.0);
  a14 = vec4(uv, 0.0, 1.0);
  a15 = vec4(uv, 0.0, 1.0);
  a16 = vec4(uv, 0.0, 1.0);
  a17 = vec4(uv, 0.0, 1.0);
  a18 = vec4(uv, 0.0, 1.0);
  a19 = vec4(uv, 0.0, 1.0);
  a20 = vec4(uv, 0.0, 1.0);
  a21 = vec4(uv, 0.0, 1.0);
  a22 = vec4(uv, 0.0, 1.0);
  a23 = vec4(uv, 0.0, 1.0);
  a24 = vec4(uv, 0.0, 1.0);
  a25 = vec4(uv, 0.0, 1.0);
  a26 = vec4(uv, 0.0, 1.0);
  a27 = vec4(uv, 0.0, 1.0);
  a28 = vec4(uv, 0.0, 1.0);
  a29 = vec4(uv, 0.0, 1.0);
  a30 = vec4(uv, 0.0, 1.0);
  a31 = vec4(uv, 0.0, 1.0);
}
