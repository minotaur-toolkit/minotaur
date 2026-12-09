; The search finds 1, but maxnum(x, 1) may return NaN for signaling NaNs,
; whereas src always returns 1 for NaN inputs. Final verification must reject it.
declare float @llvm.maxnum.f32(float, float)

define float @src(float %x, float %_reservedc) {
  %nan = fcmp uno float %x, %x
  %m = call float @llvm.maxnum.f32(float %x, float 1.0)
  %r = select i1 %nan, float 1.0, float %m
  ret float %r
}

define float @tgt(float %x, float %_reservedc) {
  %z = call float @llvm.maxnum.f32(float %x, float %_reservedc)
  ret float %z
}
