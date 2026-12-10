; Flip the second lane's sign bit without coupling poison between lanes.
; CHECK-FINAL-REGEX: (add|xor) <2 x i32> %[A-Za-z0-9_.]+, <i32 0, i32 -2147483648>
define <2 x float> @src(<2 x float> %0) {
entry:
  %1 = fneg <2 x float> %0
  %2 = shufflevector <2 x float> %0, <2 x float> %1, <2 x i32> <i32 0, i32 3>
  ret <2 x float> %2

sink:                                             ; No predecessors!
  unreachable
}
