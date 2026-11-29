p = 'kernel/drivers/media/i2c/ak7375.c'
s = open(p, encoding='utf-8').read()
if 'ak7372_cdef' not in s:
    anchor = 'static const char * const ak7375_supply_names[] = {'
    add = '''static const struct ak73xx_chipdef ak7372_cdef = {
	.reg_position	= 0x0,
	.reg_cont	= 0x2,
	.shift_pos	= 6,	/* 10 bits position values, need to << 6 */
	.mode_active	= 0x0,
	.mode_standby	= 0x40,
	.has_standby	= true,
	.focus_pos_max	= 1023,
	.focus_steps	= 1,
	.ctrl_steps	= 32,
	.ctrl_delay_us	= 1000,
	.power_delay_us	= 10000,
};

'''
    if anchor in s:
        s = s.replace(anchor, add + anchor, 1)
    else:
        print('WARNING: ak7375 supply anchor not found')
if 'asahi-kasei,ak7372' not in s:
    old = '{ .compatible = "asahi-kasei,ak7375", .data = &ak7375_cdef, },'
    new = old + '\n\t{ .compatible = "asahi-kasei,ak7372", .data = &ak7372_cdef, },'
    if old in s:
        s = s.replace(old, new, 1)
    else:
        print('WARNING: ak7375 match anchor not found')
open(p, 'w', encoding='utf-8').write(s)
print('ak7372: patched')
