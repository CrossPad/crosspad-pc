// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file PcFwDesc.cpp
 * @brief The simulator binary's firmware descriptor: which kit it is, as the
 *        CPFI block says in a board image. PcFirmware.cpp finds it in a file
 *        by its marker, so a package is judged without running it.
 */

/* Kept by the compiler and the linker however unused: it is read from the file,
 * never from code. The fields end with ';', the block with '\n'. */
#ifdef _MSC_VER
#pragma comment(linker, "/include:crosspad_pc_fw_desc")
#else
__attribute__((used))
#endif
extern "C" const char crosspad_pc_fw_desc[] =
    "CPFI-PC1;kit=" CROSSPAD_FW_KIT_ID ";version=" CROSSPAD_FW_KIT_VERSION ";name=" CROSSPAD_FW_KIT_NAME
    ";project=crosspad-pc;\n";
