/*OUTPUT_FORMAT("binary")*/

/* Static startup: __crt_start (start.S in libapp.a) -> ___libc_init -> main,
 * with no dynamic libc.dll. The old ENTRY(__start) pulled libgcc's kos32-app.o
 * (crt3.c), whose __crt_startup calls load_libc() to map /colibrios/lib/libc.dll
 * and jump into it -- i.e. the app could not start without libc.dll. Switching
 * the entry drops _start.o/kos32-app.o/libc-loader.o entirely. start.S sizes the
 * stack from __size_of_stack_reserve__, defined below to match the 8 MiB the BSS
 * reservation used to provide (deep CSS/layout recursion). */
__size_of_stack_reserve__ = 0x800000;
ENTRY(__crt_start)
SECTIONS
{
   .text 0x000000:
   {
        LONG(0x554e454D);
        LONG(0x32305445);
        LONG(1);
        LONG(__crt_start);
        LONG(___iend);
        LONG(___memsize);
        LONG(___stacktop);
        LONG(___cmdline);
        LONG(___pgmname);     /*  full path    */
        LONG(0);              /*FIXME tls data */
        LONG(__idata_start)
        LONG(__idata_end)
        LONG(_main)

        *(.init)
        *(.text)
        *(SORT(.text$*))
        *(.text.*)
        *(.glue_7t)
        *(.glue_7)
        ___CTOR_LIST__ = .; __CTOR_LIST__ = . ;
                        LONG (-1);*(.ctors); *(.ctor); *(SORT(.ctors.*));  LONG (0);
        ___DTOR_LIST__ = .; __DTOR_LIST__ = . ;
                        LONG (-1); *(.dtors); *(.dtor); *(SORT(.dtors.*));  LONG (0);
        *(.fini)
    /* ??? Why is .gcc_exc here?  */
        *(.gcc_exc)
        PROVIDE (etext = .);
        *(.gcc_except_table)
   }

   .rdata ALIGN(16) :
   {
        *(.rdata)
        *(SORT(.rdata$*))
        ___RUNTIME_PSEUDO_RELOC_LIST__ = .;
        __RUNTIME_PSEUDO_RELOC_LIST__ = .;
        *(.rdata_runtime_pseudo_reloc)
        ___RUNTIME_PSEUDO_RELOC_LIST_END__ = .;
        __RUNTIME_PSEUDO_RELOC_LIST_END__ = .;
   }

   .CRT ALIGN(16) :
   {
         ___crt_xc_start__ = . ;
        *(SORT(.CRT$XC*))  /* C initialization */
        ___crt_xc_end__ = . ;
        ___crt_xi_start__ = . ;
        *(SORT(.CRT$XI*))  /* C++ initialization */
        ___crt_xi_end__ = . ;
        ___crt_xl_start__ = . ;
        *(SORT(.CRT$XL*))  /* TLS callbacks */
    /* ___crt_xl_end__ is defined in the TLS Directory support code */
        ___crt_xp_start__ = . ;
        *(SORT(.CRT$XP*))  /* Pre-termination */
        ___crt_xp_end__ = . ;
        ___crt_xt_start__ = . ;
        *(SORT(.CRT$XT*))  /* Termination */
        ___crt_xt_end__ = . ;
   }

   .data ALIGN(64) :
   {
     	PROVIDE ( __data_start__ = .) ;
        *(.data)
        *(.data2)
        *(SORT(.data$*))
        *(.jcr)
        __CRT_MT = .;
        LONG(1);
       	PROVIDE ( __data_end__ = .) ;
        *(.data_cygwin_nocopy)
        ___iend = . ;
   }

   /* Unwind tables, AFTER ___iend on purpose.
    *
    * Nothing in this build can unwind: it is C throughout -- no libstdc++,
    * no __cxa_*, not one C++ object in ns.map -- and .eh_frame is here only
    * because gcc emits -fasynchronous-unwind-tables by default. It was 1.16
    * MiB of the flat image, sat between .rdata and .data, and the image had
    * 3 KiB left of the 16 MiB the kernel will load.
    *
    * Moved down here rather than discarded so __register_frame_info() (pulled
    * in by libgcc's __main) still has its two symbols to register. Past
    * ___iend it is outside the loaded image, exactly like .reloc/.edata/
    * .idata below, and the Makefile strips it with the same objcopy -R; what
    * the startup registers is then a zero-filled region, which reads as an
    * empty frame table.
    */
   .eh_frame ALIGN(16) :

   {

	___EH_FRAME_BEGIN___ = .;
    	*(.eh_frame*);
	__EH_FRAME_END__ = .;


   }

   .idata ALIGN(16):
   {
      __idata_start = .;
      SORT(*)(.idata$2)
      SORT(*)(.idata$3)
    /* These zeroes mark the end of the import list. */
      LONG (0); LONG (0); LONG (0); LONG (0); LONG (0);
      SORT(*)(.idata$4)
      SORT(*)(.idata$5)
      SORT(*)(.idata$6)
      SORT(*)(.idata$7)
      __idata_end = .  ;
   }

   bss ALIGN(16):
   {
        *(.bss)
        *(COMMON)
        . = ALIGN(16);
        ___cmdline = .;
        . = . + 256;
        ___pgmname = .;
        . = . + 1024 + 16;
        /* ColibriOS custom: reserve an 8 MiB stack. The stock app.lds puts
         * ___stacktop right after pgmname, leaving almost no stack, so deeply
         * nested pages (complex CSS/layout recursion, e.g. phpBB boards)
         * overflow the stack into BSS and page-fault. ESP = ___stacktop grows
         * down through this reserved region. */
        . = . + 0x800000;
        ___stacktop = .;
        ___memsize = . ;
   }

  /DISCARD/ :
  {
    *(.debug$S)
    *(.debug$T)
    *(.debug$F)
    *(.drectve)
    *(.note.GNU-stack)
    *(.comment)
    *(.debug_abbrev)
    *(.debug_info)
    *(.debug_line)
    *(.debug_frame)
    *(.debug_loc)
    *(.debug_pubnames)
    *(.debug_aranges)
    *(.debug_ranges)
  }

}
