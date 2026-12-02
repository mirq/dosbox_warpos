/* warpos-etrel.ld with .rodata inside the .text output section, for builds
 * with jump tables (makefile.wos_gcc JUMP_TABLES=1). A jump table is
 * `case label - table` words in .rodata with R_PPC_REL32 relocations, which
 * Elf2Exe2 rejects; with table and code in one section the difference is
 * final, and wos_fixrel32.py writes it in and drops the relocations. */
ENTRY(_start)

SECTIONS
{
  .text 0 : {
    _start = .;
    *(.text .text.* .gnu.linkonce.t.*)
    . = ALIGN(16);
    *(.rodata .rodata.* .gnu.linkonce.r.*)
  }
  .init 0 : { *(.init .init.*) }
  .fini 0 : { *(.fini .fini.*) }
  .ctors 0 : { __ctrslist = .; *(.ctors .ctors.*) }
  .dtors 0 : { __dtrslist = .; *(.dtors .dtors.*) }
  .data 0 : { *(.data .data.* .gnu.linkonce.d.*) }
  .sdata 0 : { *(.sdata .sdata.* .gnu.linkonce.s.*) }
  .sbss 0 (NOLOAD) : { *(.sbss .sbss.* .gnu.linkonce.sb.*) *(.scommon) }
  .bss 0 (NOLOAD) : { *(.bss .bss.* .gnu.linkonce.b.*) *(COMMON) }
  /DISCARD/ : { *(.eh_frame .eh_frame.*) *(.gcc_except_table .gcc_except_table.*) *(.comment .comment.*) *(.gnu.attributes) *(.note.GNU-stack) }
}
