#!/usr/bin/env python3
"""给主线 drivers/media/i2c/ak7375.c 补上 AK7372 兼容项。

Mi 8 主摄/副摄 VCM 是 AK7372。与 AK7375 的 12 位单寄存器写法不同，
AK7372 是 9 位位置值、分两个 8 位寄存器（0x00 高位、0x01 最低位在 bit7）
发送，和主线已支持的 AK7345 完全相同，且没有 standby 模式（0x02 写 0
即进入工作模式）。因此复用 ak7345_cdef 的参数，而不是 10/12 位 cdef。
"""

p = 'kernel/drivers/media/i2c/ak7375.c'
s = open(p, encoding='utf-8').read()

if 'ak7372_cdef' not in s:
    anchor = 'static const char * const ak7375_supply_names[] = {'
    add = '''/*
 * AK7372: 9-bit position (0..511), two 8-bit registers at 0x00/0x01
 * (bit 0 of position in bit 7 of 0x01), 0x02 active mode, no standby.
 */
static const struct ak73xx_chipdef ak7372_cdef = {
	.reg_position	= 0x0,
	.reg_cont	= 0x2,
	.shift_pos	= 7,	/* 9 bits position values, need to << 7 */
	.mode_active	= 0x0,
	.has_standby	= false,
	.focus_pos_max	= 511,
	.focus_steps	= 1,
	.ctrl_steps	= 16,
	.ctrl_delay_us	= 1000,
	.power_delay_us	= 20000,
};

'''
    if anchor not in s:
        raise SystemExit('ERROR: ak7375 supply anchor not found')
    s = s.replace(anchor, add + anchor, 1)

if 'asahi-kasei,ak7372' not in s:
    old = '\t{ .compatible = "asahi-kasei,ak7375", .data = &ak7375_cdef, },'
    new = old + '\n\t{ .compatible = "asahi-kasei,ak7372", .data = &ak7372_cdef, },'
    if old not in s:
        raise SystemExit('ERROR: ak7375 match anchor not found')
    s = s.replace(old, new, 1)

# 防止以后又误改回 10/12 位或带 standby 的定义。
for needle, desc in [
    ('.shift_pos\t= 7,', 'AK7372 shift_pos=7 (9-bit)'),
    ('.has_standby\t= false,', 'AK7372 has_standby=false'),
    ('.focus_pos_max\t= 511,', 'AK7372 focus_pos_max=511'),
    ('.ctrl_steps\t= 16,', 'AK7372 ctrl_steps=16'),
    ('{ .compatible = "asahi-kasei,ak7372", .data = &ak7372_cdef, },',
     'AK7372 compatible in of_match_table'),
]:
    if needle not in s:
        raise SystemExit(f'ERROR: AK7372 patch verification failed: {desc}')

open(p, 'w', encoding='utf-8').write(s)
print('ak7372: patched and verified (9-bit, no standby)')