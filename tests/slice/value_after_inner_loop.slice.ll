; The root is behind a loop and uses values of its last iteration. The region
; starts at the loop's block and keeps its exit branch: the root runs only
; when the loop is left.
; CHECK: region of 2 block(s) from inner, 5 instruction(s), 1 in the prefix
; CHECK: %mul0 = mul i32 %in0, 5
; CHECK: %icmp3 = icmp ult i32 %add2, %in3
; CHECK: br i1 %icmp3, label %sink, label %bb1
; CHECK: %xor4 = xor i32 %add1, %add2
; CHECK-NOT: minotaur-ghost

declare i32 @g()
define i32 @f(i32 %x, i32 %n) {
entry:
  %a = mul i32 %x, 5
  br label %inner
inner:
  %j = phi i32 [ 0, %entry ], [ %j.next, %inner ]
  %b = call i32 @g()
  %k = add i32 %b, %a
  %j.next = add i32 %j, 1
  %jc = icmp ult i32 %j.next, %n
  br i1 %jc, label %inner, label %after
after:
  %root = xor i32 %k, %j.next
  ret i32 %root
}
