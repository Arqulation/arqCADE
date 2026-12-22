-- Copyright (c) 2026 Magnominus
--
-- SPDX-License-Identifier: GPL-2.0-or-later

-- Has MAME write each frame's picture to $ARC_FRAMES as raw XRGB8888 (tools/mamecmp.sh runs it), then stop
-- after $ARC_COUNT of them. With $ARC_MEMORY set, a CPS1 board's RAM and video registers go there every frame too.
local out = assert(io.open(os.getenv("ARC_FRAMES"), "wb"))
local count, most = 0, tonumber(os.getenv("ARC_COUNT"))
local memory = os.getenv("ARC_MEMORY") and assert(io.open(os.getenv("ARC_MEMORY"), "wb"))
local function registers(name)
	local share, words = manager.machine.memory.shares[":" .. name], {}
	for i = 0, 31 do
		words[i + 1] = string.pack(">I2", share:read_u16(i * 2))
	end
	return table.concat(words)
end
local function frame()
	if count < most then
		local screen = manager.machine.screens[":screen"]
		out:write((screen:pixels()))
		if memory then
			local space = manager.machine.devices[":maincpu"].spaces["program"]
			memory:write(space:read_range(0xFF0000, 0xFFFFFF, 8), space:read_range(0x900000, 0x92FFFF, 8), registers("cps_a_regs"), registers("cps_b_regs"))
		end
		count = count + 1
		if count == most then
			out:close()
			if memory then
				memory:close()
			end
			manager.machine:exit()
		end
	end
end
arcSubscription = emu.add_machine_frame_notifier and emu.add_machine_frame_notifier(frame) or emu.register_frame_done(frame)
