-- Copyright (c) 2026 Magnominus
--
-- SPDX-License-Identifier: GPL-2.0-or-later

-- Has MAME write each frame's picture to $ARC_FRAMES as raw XRGB8888 (tools/mamecmp.sh runs it), then stop
-- after $ARC_COUNT of them.
local out = assert(io.open(os.getenv("ARC_FRAMES"), "wb"))
local count, most = 0, tonumber(os.getenv("ARC_COUNT"))
local function frame()
	if count < most then
		local screen = manager.machine.screens[":screen"]
		out:write((screen:pixels()))
		count = count + 1
		if count == most then
			out:close()
			manager.machine:exit()
		end
	end
end
arcSubscription = emu.add_machine_frame_notifier and emu.add_machine_frame_notifier(frame) or emu.register_frame_done(frame)
