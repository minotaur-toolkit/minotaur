; Like shuffle5, but the shuffle itself is returned, so the xor stays a vector.
; CHECK-FINAL-ANY: xor <4 x i1> %1, <i1 false, i1 true, i1 false, i1 true>
; CHECK-FINAL-ANY: xor <4 x i1> %1, <i1 true, i1 false, i1 true, i1 false>
define <4 x i1> @slice(<4 x i32> %0) {
entry:
  %1 = icmp eq <4 x i32> %0, <i32 8, i32 0, i32 16777226, i32 0>
  %2 = icmp ne <4 x i32> %0, <i32 8, i32 0, i32 16777226, i32 0>
  %3 = shufflevector <4 x i1> %1, <4 x i1> %2, <4 x i32> <i32 0, i32 5, i32 2, i32 7>
  ret <4 x i1> %3
}
