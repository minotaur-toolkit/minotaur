; Only the root's own operands see what the freeze picked, and they are all
; replaced with it, so the freeze is copied.
; CHECK: %freeze0 = freeze i32 %in0
; CHECK: %and2 = and i32 %freeze0, %add1

define i32 @f(i32 %x) {
  %fr = freeze i32 %x
  %a = add i32 %fr, 1
  %root = and i32 %a, %fr
  ret i32 %root
}
