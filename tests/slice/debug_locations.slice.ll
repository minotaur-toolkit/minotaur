; Debug locations name the original function and are dropped.
; CHECK: %__n1 = sub i32 %__n0, %__n3
; CHECK-NOT: %__n3, !dbg

define i32 @f(i32 %x, i32 %y) !dbg !4 {
  %a = add i32 %x, %y, !dbg !7
  %root = sub i32 %a, %y, !dbg !8
  ret i32 %root, !dbg !8
}
!llvm.dbg.cu = !{!0}
!llvm.module.flags = !{!2, !3}
!0 = distinct !DICompileUnit(language: DW_LANG_C99, file: !1, emissionKind: FullDebug)
!1 = !DIFile(filename: "t.c", directory: "/")
!2 = !{i32 2, !"Dwarf Version", i32 4}
!3 = !{i32 2, !"Debug Info Version", i32 3}
!4 = distinct !DISubprogram(name: "f", scope: !1, file: !1, line: 1, type: !5, unit: !0)
!5 = !DISubroutineType(types: !6)
!6 = !{}
!7 = !DILocation(line: 2, column: 3, scope: !4)
!8 = !DILocation(line: 3, column: 3, scope: !4)
