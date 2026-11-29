#!/usr/bin/env python3
"""Generate the COD3035X microphone power sequences (cod3035x_seq.h) from
Samsung's GPL cod3035x.h, following cod3035x.c (codec_initialize, set_fmt,
hw_params, capture_init, mic_bias_ev, power_on_mic1, adc_mute_work and the
matching power-down functions) for the A40: main mic (MIC1) to ADC L/R,
48 kHz S16 I2S, mic bias 1 = 1 and bias LDO = 3 from the stock DT.

Usage: gen_cod3035x_seq.py cod3035x.h > cod3035x_seq.h
Each entry is { reg, mask, value } (mask 0xff = plain write) or a delay
{ SEQ_DELAY, 0, milliseconds }.
"""
import re, sys

src = open(sys.argv[1]).read()
defs = {}
for m in re.finditer(r"^#define\s+(\w+)[ \t]+(.+?)\s*(?:/\*.*)?$", src, re.M):
    defs[m.group(1)] = m.group(2).strip()


def ev(expr):
    expr = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]*\b", r"\1", expr)
    expr = re.sub(r"\bBIT\(", "(1 << (", expr).replace("(1 << (", "(1 << (")
    if "(1 << (" in expr:
        expr = re.sub(r"\(1 << \(([^()]*)\)", r"(1 << (\1))", expr)
    def sub(m):
        n = m.group(0)
        if n in defs:
            return "(" + str(ev(defs[n])) + ")"
        raise KeyError(n)
    py = re.sub(r"\b(?!MASK\b)[A-Za-z_]\w*\b", sub, expr)
    return int(eval(py, {"MASK": lambda w, sh: ((1 << w) - 1) << sh}))


def R(name):
    return ev("COD3035X_" + name)


W = lambda reg, val: ("w", reg, val)
U = lambda reg, mask, val: ("u", reg, mask, val)
D = lambda ms: ("d", ms)

MB1 = 1    # mic-bias1-voltage
MBLDO = 3  # mic-bias-ldo-voltage

init = [
    W("05_IRQ1M", "0x00"), W("06_IRQ2M", "0x00"), W("07_IRQ3M", "0x53"), W("08_IRQ4M", "0x53"),
    W("3D_OVP_1", "0xD7"), W("84_CTR_POP1", "0xBE"),
    W("A6_IMP_CNT11", "0x42"), W("93_CTR_DLY6", "0x00"), W("94_JACK_CTR", "0x00"),
    W("8E_CTR_DLY1", "0xC0"), W("8F_CTR_DLY2", "0xC0"),
    W("9A_TEST3", "0x01"), W("44_IF1_FORMAT4", "0xFF"),
    W("B0_AUTO_HP1", "0xA0"), W("B4_AUTO_HP5", "0x01"), W("B5_AUTO_HP6", "0xFC"),
    W("B6_AUTO_HP7", "0xFF"), W("B7_AUTO_HP8", "0xB7"), W("B8_AUTO_HP9", "0x55"),
    W("BA_AUTO_HP11", "0x02"), W("BB_AUTO_HP12", "0x66"), W("BE_ODSEL2", "0x60"),
    W("54_AVC1", "0x8F"), W("55_AVC2", "0x78"), W("57_AVC4", "0x00"),
    W("E1_PRESET_AVC", "0xF1"), W("E3_PRESET_AVC", "0x00"), W("E5_PRESET_AVC", "0x00"),
    W("E7_PRESET_AVC", "0x00"), W("E8_PRESET_AVC", "0x00"), W("E9_PRESET_AVC", "0x00"),
    W("EA_PRESET_AVC", "0x01"), W("F2_PRESET_AVC", "0x03"), W("F3_PRESET_AVC", "0x1F"),
    W("F4_PRESET_AVC", "0x55"), W("5A_AVC7", "0x44"), W("F5_PRESET_AVC", "0x1A"),
    W("F6_PRESET_AVC", "0xC6"),
    W("1B_SDM_STR", "0x01"), W("80_PDB_ACC1", "0x02"), D(100), W("80_PDB_ACC1", "0x03"),
    U("81_PDB_ACC2", "T_PDB_IMP_MASK", "T_PDB_IMP_MASK"),
    W("7C_LPF_AD", "0x1F"), W("46_ADC1", "0x0c"), W("4B_ADC2", "0x0c"),
    U("D0_CTRL_IREF1", "CTMI_VCM_MASK | CTMI_MIX_MASK", "(CTMI_VCM_4U << CTMI_VCM_SHIFT) | CTMI_MIX_2U"),
    U("D1_CTRL_IREF2", "CTMI_INT1_MASK", "CTMI_INT1_4U"),
    U("D2_CTRL_IREF3", "CTMI_MIC2_MASK | CTMI_MIC1_MASK", "(CTMI_MIC2_2U << CTMI_MIC2_SHIFT) | CTMI_MIC1_2U"),
    U("D3_CTRL_IREF4", "CTMI_MIC_BUFF_MASK | CTMI_MIC3_MASK", "(CTMI_MIC_BUFF_2U << CTMI_MIC_BUFF_SHIFT) | CTMI_MIC3_2U"),
    W("47_AVOLL1", "0x18"), W("48_AVOLR1", "0x18"),
    W("20_VOL_AD1", "0x54"), W("21_VOL_AD2", "0x54"), W("22_VOL_AD3", "0x54"),
    W("51_DVOLL", "0x54"), W("52_DVOLR", "0x54"), W("10_PD_REF", "0x10"),
    U("19_CTRL_REF", "CTRV_MCB1_MASK", "(%d << CTRV_MCB1_SHIFT)" % MB1),
    U("83_CTR_MCB", "CTRV_MCB_LDO_MASK", "(%d << CTRV_MCB_LDO_SHIFT)" % MBLDO),
    # dai_set_fmt + hw_params (48 kHz, 16 bit)
    W("41_IF1_FORMAT1", "0x00"), W("42_IF1_FORMAT2", "0x10"), W("43_IF1_FORMAT3", "0x20"),
    U("42_IF1_FORMAT2", "I2S1_DL_MASK", "I2S1_DL_16BIT"),
    U("43_IF1_FORMAT3", "I2S1_XFS_MASK", "I2S1_XFS_32FS"),
    U("53_UHQA", "UHQA_MODE_MASK", "UHQA_DISABLE"),
    U("4A_DMIC2", "DMIC_ST1_MASK | DMIC_ST0_MASK",
      "(DMIC_ST1_DISABLE << DMIC_ST1_SHIFT) | (DMIC_ST0_DISABLE << DMIC_ST0_SHIFT)"),
]

mic_on = [
    # mixer_paths dev-main-mic: ADCL/ADCR <- MIC1, "MIC1 On"
    U("6C_MIC_ON", "EN_MIC1_MASK", "EN_MIC1_MASK"),
    # VMID supply: capture_init
    W("44_IF1_FORMAT4", "0xFF"),
    U("46_ADC1", "ADC1_MUTE_AD_EN_MASK", "ADC1_MUTE_AD_EN_MASK"),
    U("40_DIGITAL_POWER", "PDB_DACDIG_MASK", "PDB_DACDIG_MASK"),
    U("40_DIGITAL_POWER", "PDB_ADCDIG_MASK", "PDB_ADCDIG_MASK"),
    U("40_DIGITAL_POWER", "RSTB_DAT_AD_MASK", "0"),
    U("40_DIGITAL_POWER", "RSTB_DAT_AD_MASK", "RSTB_DAT_AD_MASK"),
    U("4B_ADC2", "ADC2_PDB_ADCDIG2_MASK", "ADC2_PDB_ADCDIG2_MASK"),
    W("BC_ODSEL0", "0x03"),
    U("10_PD_REF", "PDB_VMID_MASK", "PDB_VMID_MASK"),
    U("19_CTRL_REF", "CTMF_VMID_MASK", "(CTMF_VMID_1K_OM << CTMF_VMID_SHIFT)"),
    U("11_PD_AD1", "EN_DSML_PREQ_MASK | EN_DSMR_PREQ_MASK", "EN_DSML_PREQ_MASK | EN_DSMR_PREQ_MASK"),
    U("13_PD_AD3", "EN_DSMC_PREQ_MASK", "EN_DSMC_PREQ_MASK"),
    U("10_PD_REF", "PDB_IGEN_MASK", "PDB_IGEN_MASK"),
    # mic bias 1 (MIC2 bias off): PDB_MCB1 | PDB_MCB_LDO_CODEC
    U("10_PD_REF", "PDB_MCB1_MASK | PDB_MCB_LDO_CODEC_MASK", "PDB_MCB1_MASK | PDB_MCB_LDO_CODEC_MASK"),
    # MIC1_PGA: cod3035_power_on_mic1 (mixer switches MIC1L/MIC1R restored at the end)
    U("25_MIX_AD1", "EN_MIX_MIC1L_MASK | EN_MIX_MIC1R_MASK", "0"),
    U("26_MIX_ADC", "EN_MIX_MIC1C_MASK", "0"),
    U("10_PD_REF", "PDB_IGEN_AD_MASK", "PDB_IGEN_AD_MASK"),
    U("12_PD_AD2", "PDB_MIC_BST1_MASK | PDB_MIC_PGA1_MASK", "PDB_MIC_BST1_MASK | PDB_MIC_PGA1_MASK"),
    U("11_PD_AD1", "PDB_MIXL_MASK | PDB_MIXR_MASK", "PDB_MIXL_MASK | PDB_MIXR_MASK"),
    U("13_PD_AD3", "PDB_MIXC_MASK", "PDB_MIXC_MASK"),
    U("11_PD_AD1", "PDB_DSML_MASK | PDB_DSMR_MASK", "PDB_DSML_MASK | PDB_DSMR_MASK"),
    U("13_PD_AD3", "PDB_DSMC_MASK", "PDB_DSMC_MASK"),
    U("13_PD_AD3", "RESETB_BST1_MASK", "0"),
    U("25_MIX_AD1", "EN_MIX_MIC1L_MASK | EN_MIX_MIC1R_MASK", "EN_MIX_MIC1L_MASK | EN_MIX_MIC1R_MASK"),
    D(50),
    U("13_PD_AD3", "EN_BST_DIODE_MASK", "0"),
    U("13_PD_AD3", "RESETB_BST1_MASK", "RESETB_BST1_MASK"),
    U("11_PD_AD1", "EN_DSML_PREQ_MASK | EN_DSMR_PREQ_MASK", "0"),
    U("13_PD_AD3", "EN_DSMC_PREQ_MASK", "0"),
    U("19_CTRL_REF", "CTMF_VMID_MASK", "(CTMF_VMID_60K_OM << CTMF_VMID_SHIFT)"),
    U("11_PD_AD1", "RESETB_DSML_MASK | RESETB_DSMR_MASK", "RESETB_DSML_MASK | RESETB_DSMR_MASK"),
    U("13_PD_AD3", "RESETB_DSMC_MASK", "RESETB_DSMC_MASK"),
    # ADC POST_PMU -> adc_mute_work
    D(200),
    U("46_ADC1", "ADC1_MUTE_AD_EN_MASK", "0"),
    D(2),
    W("44_IF1_FORMAT4", "0xE4"),
]

mic_off = [
    U("46_ADC1", "ADC1_MUTE_AD_EN_MASK", "ADC1_MUTE_AD_EN_MASK"),
    U("11_PD_AD1", "RESETB_DSML_MASK | RESETB_DSMR_MASK", "0"),
    U("13_PD_AD3", "RESETB_DSMC_MASK", "0"),
    U("11_PD_AD1", "PDB_DSML_MASK | PDB_DSMR_MASK", "0"),
    U("13_PD_AD3", "PDB_DSMC_MASK", "0"),
    U("11_PD_AD1", "PDB_MIXL_MASK | PDB_MIXR_MASK", "0"),
    U("13_PD_AD3", "PDB_MIXC_MASK", "0"),
    U("12_PD_AD2", "PDB_MIC_BST1_MASK | PDB_MIC_PGA1_MASK", "0"),
    U("10_PD_REF", "PDB_IGEN_AD_MASK", "0"),
    U("10_PD_REF", "PDB_MCB1_MASK | PDB_MCB_LDO_CODEC_MASK", "0"),
    U("10_PD_REF", "PDB_VMID_MASK", "0"),
    W("BC_ODSEL0", "0x00"),
    U("4B_ADC2", "ADC2_PDB_ADCDIG2_MASK", "0"),
    U("40_DIGITAL_POWER", "RSTB_DAT_AD_MASK", "0"),
    U("40_DIGITAL_POWER", "PDB_ADCDIG_MASK", "0"),
    W("44_IF1_FORMAT4", "0xFF"),
    U("25_MIX_AD1", "EN_MIX_MIC1L_MASK | EN_MIX_MIC1R_MASK", "0"),
    U("6C_MIC_ON", "EN_MIC1_MASK", "0"),
]


def emit(name, seq):
    print("static const struct cod_seq %s[] = {" % name)
    for e in seq:
        if e[0] == "d":
            print("\t{ SEQ_DELAY, 0, %d }," % e[1])
        elif e[0] == "w":
            print("\t{ 0x%02x, 0xff, 0x%02x },\t/* %s */" % (R(e[1]), ev(e[2]) & 0xff, e[1]))
        else:
            mask, val = ev(e[2]) & 0xff, ev(e[3]) & 0xff
            assert mask and not (val & ~mask), (e, mask, val)
            print("\t{ 0x%02x, 0x%02x, 0x%02x },\t/* %s */" % (R(e[1]), mask, val, e[1]))
    print("};\n")


print("/* SPDX-License-Identifier: GPL-2.0 */")
print("/* Generated by tools/gen_cod3035x_seq.py from Samsung's cod3035x.h (GPL-2.0). */")
print("#define SEQ_DELAY 0x100\n")
print("struct cod_seq { u16 reg; u8 mask; u8 val; };\n")
emit("cod_init", init)
emit("cod_mic_on", mic_on)
emit("cod_mic_off", mic_off)
