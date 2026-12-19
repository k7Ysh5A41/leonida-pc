	/* the menu's thread check (fs:-0x180, PS5 TLS) -> always the script thread: we only call it from there */
	static const uint8_t want[] = {0x64, 0x48, 0x8b, 0x1c, 0x25, 0, 0, 0, 0};
	uint8_t* g = (uint8_t*)(MENU_BASE + L.entry + 0x22);
	if (L.guard == L.entry + 0x4a && !memcmp(g, want, sizeof(want))) {
		uint8_t jmp[4] = {0xb0, 0x01, 0xeb, (uint8_t)(L.guard + 0xb - (L.entry + 0x22 + 4))}; /* mov al,1; jmp past setnz */
		memcpy(g, jmp, 4);
	} else
		return 0;

	/* imports */
	*(void**)(MENU_BASE + L.impA) = (void*)imp_gettimeofday;
	*(void**)(MENU_BASE + L.impB) = (void*)imp_utc_to_local;
	void* imps[7] = {imp_open, imp_write, imp_close, imp_mkdir, imp_rename, imp_lseek, imp_read};
	memcpy((void*)(MENU_BASE + L.impTable), imps, sizeof(imps));
	*(uint64_t*)(g_block + 0x10) = 0; /* game base: PS5 base-relative operands were rewritten to absolute */
	*(uint64_t*)(g_block + 0x20) = MENU_BASE;
	*(uint64_t*)(g_block + 0x30) = (uint64_t)pc_pad_read;
	*(uint64_t*)(g_block + 0x38) = g_low + L.acq_orig;
	*(void**)(CTRL_BASE + 0x800) = g_zeros;
	*(uint32_t*)(CTRL_BASE + 0x83c) = 1;
	*(uint32_t*)(g_zeros + 0xfc50) = 0x31464f48u; /* HOF1 */
	*(uint32_t*)(g_zeros + 0xfc78) = 0x314e4148u; /* HAN1 */
	*(uint32_t*)(g_zeros + 0xfca0) = 0x31544448u; /* HDT1 */
	*(void**)(MENU_BASE + L.flag) = g_block;
	*(uint64_t*)(MENU_BASE + L.chain[0]) = (uint64_t)pc_pad_read;
	*(uint64_t*)(MENU_BASE + L.chain[1]) = 0; /* pc_image handles the Xbox ABI directly */
	*(uint64_t*)(MENU_BASE + L.chain[2]) = g_low + L.acq_orig;
	for (int i = 0; i < 3; ++i) *(uint64_t*)(g_low + LOW_FAKESLOT + 8 * i) = MENU_BASE + L.ours[i]; /* what its watchdog reads */
	static const uint8_t stub[] = {0x57, 0xff, 0x15, 0x39, 0, 0, 0, 0x5f, 0xc3}; /* push rdi; call [rip+0x39]; pop rdi; ret */
	memcpy(page, stub, sizeof(stub));
	*(uint64_t*)(page + 0x40) = MENU_BASE + L.entry;
	g_entry_stub = (Entry)page;
