/* VPE1 image. Absolute link at KSEG0 0x83f00000. No GP relocation. */
OUTPUT_ARCH(mips)
OUTPUT_FORMAT("elf32-tradbigmips")
ENTRY(_start)

MEMORY
{
	vpe (rwx) : ORIGIN = 0x83f00000, LENGTH = 0x20000
}

SECTIONS
{
	.text 0x83f00000 :
	{
		KEEP(*(.text.start))
		*(.text .text.*)
		KEEP(*(.rodata.fixups))
		*(.rodata .rodata.*)
	} > vpe

	/* EBase must be 4 KiB aligned: own exception vectors, see start.S. */
	.vectors 0x83f01000 :
	{
		KEEP(*(.vectors))
	} > vpe

	.data :
	{
		*(.data .data.*)
		*(.sdata .sdata.*)
	} > vpe

	.bss :
	{
		_bss_start = .;
		*(.bss .bss.*)
		*(.sbss .sbss.*)
		*(COMMON)
		. = ALIGN(4);
		_bss_end = .;
	} > vpe

	. = ALIGN(8);
	_stack = . + 2048;

	/DISCARD/ :
	{
		*(.reginfo)
		*(.MIPS.abiflags)
		*(.MIPS.stubs)
		*(.pdr)
		*(.comment)
		*(.gnu.attributes)
		*(.mdebug*)
		*(.eh_frame*)
	}

	ASSERT(_stack <= 0x83f20000, "VPE image does not fit below ramoops at 0x83f20000 (DT vpe1@3f00000, 128 KiB)")
}
