; The loop is only entered when %n is positive and %x is not zero. No operand
; of the root comes from above the loop, but both links above it can be left,
; so they are copied as guards: with other inputs the root would not have run.
; Each test stays in the block that branches on it. The loop's own branch
; comes after the root and is not part of the slice.
; CHECK: 3 instruction(s) in 3 block(s)
; CHECK: %icmp0 = icmp sgt i32 %in0, 0
; CHECK: br i1 %icmp0, label %bb1, label %sink
; CHECK: %icmp1 = icmp ne i32 %in1, 0
; CHECK: br i1 %icmp1, label %bb2, label %sink
; CHECK: %udiv2 = udiv i32 %in2, %in1
; CHECK-NOT: icmp ult

declare i1 @g()
define i32 @f(i32 %x, i32 %y, i32 %n) {
entry:
  %pos = icmp sgt i32 %n, 0
  br i1 %pos, label %check, label %out
check:
  %nz = icmp ne i32 %x, 0
  br i1 %nz, label %loop, label %out
loop:
  %i = phi i32 [ 0, %check ], [ %next, %loop ]
  %root = udiv i32 %y, %x
  %next = add i32 %i, 1
  %c = icmp ult i32 %next, %n
  br i1 %c, label %loop, label %out
out:
  ret i32 0
}
