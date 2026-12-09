; Synthesis must allow the source's signaling-NaN choice and verify the
; resulting maxnum(x, 1) rewrite with Alive2's full refinement checker.
declare float @llvm.maxnum.f32(float, float)

define float @src(float %x, float %_reservedc) {
  %y = call float @llvm.maxnum.f32(float 0.0, float %x)
  %z = call float @llvm.maxnum.f32(float %y, float 1.0)
  ret float %z
}

define float @tgt(float %x, float %_reservedc) {
  %z = call float @llvm.maxnum.f32(float %x, float %_reservedc)
  ret float %z
}
