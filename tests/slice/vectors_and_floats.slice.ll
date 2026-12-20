; Fixed vectors and floating-point values, with their flags.
; CHECK: %sitofp0 = sitofp <4 x i32> %in0 to <4 x float>
; CHECK: %fadd1 = fadd nnan <4 x float> %sitofp0, %in1
; CHECK: shufflevector <4 x float> %fadd1, <4 x float> %in1, <4 x i32> <i32 0, i32 5, i32 2, i32 7>

define <4 x float> @f(<4 x float> %x, <4 x i32> %y) {
  %c = sitofp <4 x i32> %y to <4 x float>
  %s = fadd nnan <4 x float> %x, %c
  %root = shufflevector <4 x float> %s, <4 x float> %x, <4 x i32> <i32 0, i32 5, i32 2, i32 7>
  ret <4 x float> %root
}
