/*
 * presets_blob.c - embeds libpmsoft's presets.bin (made by its tools/pack-presets.py) in libpm4.
 * Public domain (this file only). PRESETS_BIN is the file's absolute path, set by the Makefile.
 */
__asm__("\t.section .rodata.pm4_presets,\"a\"\n"
        "\t.balign 4\n"
        "\t.globl pm4_presets_bin\n"
        "pm4_presets_bin:\n"
        "\t.incbin \"" PRESETS_BIN "\"\n"
        "\t.globl pm4_presets_bin_end\n"
        "pm4_presets_bin_end:\n"
        "\t.byte 0\n"
        "\t.previous\n");
