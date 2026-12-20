; CHECK: [online] synthesized solution:
; The lane that the insert overwrites can hold anything.
; CHECK-ANY: (insertelement half (reservedconst <2 x half> |<2 x half> <half +inf, half poison>|) (var half %in0) (reservedconst i16 |i16 1|))
; CHECK-ANY: (insertelement half (reservedconst <2 x half> |<2 x half> <half +inf, half 0.000000e+00>|) (var half %in0) (reservedconst i16 |i16 1|))
define <2 x half> @extractelement_out_of_range(<2 x half> %x, half %f) {
  %b = insertelement <2 x half> poison, half %f, i32 1
  %c = insertelement <2 x half> %b, half 0xH7C00, i32 0
  ret <2 x half> %c
}