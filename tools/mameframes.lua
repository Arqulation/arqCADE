-- Copyright (c) 2026 Magnominus
--
-- SPDX-License-Identifier: GPL-2.0-or-later

-- Has MAME write each frame's picture to $ARC_FRAMES as raw XRGB8888 (tools/mamecmp.sh runs it), then stop
-- after $ARC_COUNT of them. With $ARC_MEMORY set, a CPS1 or System 16 board's memories go there every frame too.
local out = assert(io.open(os.getenv("ARC_FRAMES"), "wb"))
local count, most = 0, tonumber(os.getenv("ARC_COUNT"))
local memory = os.getenv("ARC_MEMORY") and assert(io.open(os.getenv("ARC_MEMORY"), "wb"))
local shares = manager.machine.memory.shares
-- System 16B's and System 16A's, and of the boards after them with the same names
local sega = { { ":workram", 0x4000 }, { ":tileram", 0x10000 }, { ":textram", 0x1000 }, { ":paletteram", 0x1000 }, { ":sprites", 0x800 } }
local device = shares[":mainpcb:tileram"] and ":mainpcb" or ""  -- the X Board is a device in MAME, and has two work RAMs
if device ~= "" then
	sega = { { ":mainpcb:backup1", 0x4000 }, { ":mainpcb:backup2", 0x4000 } }
	for _, name in ipairs({ "tileram", "textram", "paletteram", "sprites" }) do
		sega[#sega + 1] = { ":mainpcb:" .. name, 0x1000 }
	end
elseif shares[":mainpcb:videoram"] then  -- System 32, a device too; Multi 32's work RAM, twice as large, has no name
	device = ":mainpcb"
	sega = { shares[":mainpcb:workram"] and { ":mainpcb:workram", 0x10000 } or { 0x200000, 0x20000 }, { ":mainpcb:videoram", 0x20000 },
		{ ":mainpcb:spriteram", 0x20000 }, { ":mainpcb:paletteram.0", 0x8000, true } }  -- (MAME keeps twice as much of it, and uses half)
elseif shares[":share1"] and not os.getenv("KIT_PLACES") then  -- System 24, whose chips keep their RAM to themselves: what the first 68000 sees
	sega = { { 0x080000, 0x40000 }, { 0xF00000, 0x40000 }, { 0x200000, 0x10000 }, { 0x400000, 0x4000 }, { 0x600000, 0x40000 } }
elseif shares[":ysprites"] then  -- the Y Board
	sega = { { ":shareram", 0x10000 }, { ":ysprites", 0x10000 }, { ":rotateram", 0x800 }, { ":paletteram", 0x4000 }, { ":bsprites", 0x1000 } }
elseif os.getenv("KIT_PLACES") then  -- Taito's, where every set has its own addresses (tools/taitoplaces.py lists them)
	sega = dofile(os.getenv("KIT_PLACES"))[manager.machine.system.name]
elseif not shares[":workram"] then
	sega[1], sega[2] = { ":nvram", 0x4000 }, { ":tileram", 0x8000 }
end
for _, part in ipairs(sega) do  -- (other boards of the family have more of some)
	part[2] = not part[3] and shares[part[1]] and shares[part[1]].size or part[2]
end
local function words(name, size)
	if name == "pcr" then  -- (Taito's color chip keeps its RAM to itself)
		local ok, bytes = pcall(function() return emu.item((manager.machine.devices[":tc0110pcr"] or manager.machine.devices[":tc0110pcr_1"]).items["0/m_ram"]):read_block(0, size) end)
		return ok and bytes and #bytes == size and (bytes:gsub("(.)(.)", "%2%1")) or string.rep("\0", size)
	end
	if type(name) == "number" then
		local space = manager.machine.devices[device .. ":maincpu"].spaces["program"]
		local bytes = space:read_range(name, name + size - 1, 8)
		return device == "" and space.data_width > 8 and bytes or (bytes:gsub("(.)(.)", "%2%1"))  -- (a V70 has the low byte first, and so has arcrun a Z80's)
	end
	local share, w = shares[name], {}
	for i = 0, size // 8 - 1 do
		w[i + 1] = string.pack(">I2I2I2I2", share:read_u16(i * 8), share:read_u16(i * 8 + 2), share:read_u16(i * 8 + 4), share:read_u16(i * 8 + 6))
	end
	return table.concat(w)
end
local function registers(name)
	local share, words = shares[":" .. name], {}
	for i = 0, 31 do
		words[i + 1] = string.pack(">I2", share:read_u16(i * 2))
	end
	return table.concat(words)
end
-- The screen's own pixels() are of the picture before, in the colors of this one: the snapshot is what a monitor shows
-- (with -snapview native -norotate, and at its own size).
local video, snap, views = manager.machine.video, nil, nil
-- MAME starts with eight colors in turn where a program never writes any, though that memory is 0. What starts otherwise isn't such
-- memory, and stays: colors from a PROM, or a chip's fixed table of what its colors look like.
for _, palette in pairs(manager.machine.palettes) do
	local unset = true
	for i = 0, palette.entries - 1 do
		local start = (i & 1 ~= 0 and 0xFF0000 or 0) | (i & 2 ~= 0 and 0xFF00 or 0) | (i & 4 ~= 0 and 0xFF or 0)
		unset = unset and palette:pen_color(i) & 0xFFFFFF == start
	end
	for i = 0, unset and palette.entries - 1 or -1 do
		palette:set_pen_color(i, 0xFF000000)
	end
end
-- Every frame at one size ($KIT_SIZE, as 320x224): a chip in MAME may set up its screen otherwise for a while
local wide, high = (os.getenv("KIT_SIZE") or ""):match("(%d+)x(%d+)")
local gap = tonumber(os.getenv("KIT_GAP") or "") or 0  -- the dots that a view leaves between two screens: they are cut out
local function fitted(pixels, width, height)
	if not wide or (width == tonumber(wide) and height == tonumber(high)) then
		return pixels
	end
	local rows, w = {}, tonumber(wide)
	if gap > 0 and width == w + gap and height == tonumber(high) then
		for y = 1, height do
			local from, half = (y - 1) * width * 4, w * 2
			rows[y] = pixels:sub(from + 1, from + half) .. pixels:sub(from + half + gap * 4 + 1, from + width * 4)
		end
		return table.concat(rows)
	end
	for y = 1, tonumber(high) do
		local row = y <= height and pixels:sub((y - 1) * width * 4 + 1, ((y - 1) * width + math.min(width, w)) * 4) or ""
		rows[y] = row .. string.rep("\0", w * 4 - #row)
	end
	return table.concat(rows)
end
local function frame()
	if count < most then
		local screen = manager.machine.screens[device .. ":screen"] or manager.machine.screens[":lscreen"]
		if snap == nil then
			local ok, width, height = pcall(function() return video:snapshot_size() end)
			if (os.getenv("KIT_VIEW") or "") ~= "" then  -- (all of the screens: the size is what MAME was asked for)
				screen = { width = width, height = height }
				views = screen
			end
			snap = ok and width == screen.width and height == screen.height
			if not snap then
				print("pictures are the screen's own: a snapshot would be " .. tostring(width) .. "x" .. tostring(height) .. ", and it is " .. screen.width .. "x" .. screen.height)
			end
		end
		screen = views or screen
		out:write(fitted(snap and video:snapshot_pixels() or (screen:pixels()), screen.width, screen.height))
		if memory and (shares[device .. ":textram"] or shares[":ysprites"] or shares[":share1"] or shares[":mainpcb:videoram"] or os.getenv("KIT_PLACES")) then
			for _, s in ipairs(sega) do
				memory:write(words(s[1], s[2]))
			end
		elseif memory then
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
