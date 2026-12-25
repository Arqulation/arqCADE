-- Copyright (c) 2026 Magnominus
--
-- SPDX-License-Identifier: GPL-2.0-or-later

-- Has MAME write each frame's picture to $ARC_FRAMES as raw XRGB8888 (tools/mamecmp.sh runs it), then stop
-- after $ARC_COUNT of them. With $ARC_MEMORY set, a CPS1 or System 16 board's memories go there every frame too.
if arcSubscription then  -- (MAME runs this again whenever it resets the machine, as for a watchdog: what the first run began goes on)
	arcReset()
	return
end
local out = assert(io.open(os.getenv("ARC_FRAMES"), "wb"))
local count, most = 0, tonumber(os.getenv("ARC_COUNT"))
function arcReset()
	print("MAME reset the machine after picture " .. count)
end
if os.getenv("KIT_PATCHES") then  -- (kit/patches.txt: bytes that both emulators put into a set's memories before it starts)
	for line in io.lines(os.getenv("KIT_PATCHES")) do
		if line:match("^(%S+)") == manager.machine.system.name then
			for place, at, bytes in line:gmatch("(%S+):(%x+)=(%x+)") do
				local who, name = place:match("^(%l+)/(.+)$")
				name = ":" .. (name or place)
				local memory, write = manager.machine.memory.regions[name] or manager.machine.memory.shares[name], "write_u8"
				if name:sub(2, 2) == "@" then  -- (what a processor sees there: where MAME has a decoded program in no memory of a name)
					memory, write = manager.machine.devices[":" .. name:sub(3)].spaces["program"], "write_direct_u8"
				end
				for n = 0, who == "ours" and -1 or #bytes / 2 - 1 do
					memory[write](memory, tonumber(at, 16) + n, tonumber(bytes:sub(2 * n + 1, 2 * n + 2), 16))
				end
			end
		end
	end
end
local memory = os.getenv("ARC_MEMORY") and assert(io.open(os.getenv("ARC_MEMORY"), "wb"))
local shares = manager.machine.memory.shares
-- System 16B's and System 16A's, and of the boards after them with the same names
local sega = { { ":workram", 0x4000 }, { ":tileram", 0x10000 }, { ":textram", 0x1000 }, { ":paletteram", 0x1000 }, { ":sprites", 0x800 } }
local places = os.getenv("KIT_PLACES") and dofile(os.getenv("KIT_PLACES"))[manager.machine.system.name]  -- (where every set has its own: tools/places.py lists them)
local device = not places and shares[":mainpcb:tileram"] and ":mainpcb" or ""  -- the X Board is a device in MAME, and has two work RAMs
if places and places.random then  -- (the nth random number that a program reads is the same as in arqCADE, whatever the time: arcrun's -even)
	local series, taps = 0, {}
	arcTaps = taps  -- (or they are collected)
	for n, place in ipairs(places.random) do
		local cpu, at = place:match("^(.+)@(%x+)$")
		at = tonumber(at, 16)
		taps[n] = manager.machine.devices[cpu].spaces["program"]:install_read_tap(at, at, "random" .. n, function()
			series = (series * 1664525 + 1013904223) & 0xFFFFFFFF
			return series >> 16 & 0xFF
		end)
	end
end
if places then
	sega = places
elseif device ~= "" then
	sega = { { ":mainpcb:backup1", 0x4000 }, { ":mainpcb:backup2", 0x4000 } }
	for _, name in ipairs({ "tileram", "textram", "paletteram", "sprites" }) do
		sega[#sega + 1] = { ":mainpcb:" .. name, 0x1000 }
	end
elseif shares[":mainpcb:videoram"] then  -- System 32, a device too; Multi 32's work RAM, twice as large, has no name
	device = ":mainpcb"
	sega = { shares[":mainpcb:workram"] and { ":mainpcb:workram", 0x10000 } or { 0x200000, 0x20000 }, { ":mainpcb:videoram", 0x20000 },
		{ ":mainpcb:spriteram", 0x20000 }, { ":mainpcb:paletteram.0", 0x8000, true } }  -- (MAME keeps twice as much of it, and uses half)
elseif shares[":share1"] then  -- System 24, whose chips keep their RAM to themselves: what the first 68000 sees
	sega = { { 0x080000, 0x40000 }, { 0xF00000, 0x40000 }, { 0x200000, 0x10000 }, { 0x400000, 0x4000 }, { 0x600000, 0x40000 } }
elseif shares[":ysprites"] then  -- the Y Board
	sega = { { ":shareram", 0x10000 }, { ":ysprites", 0x10000 }, { ":rotateram", 0x800 }, { ":paletteram", 0x4000 }, { ":bsprites", 0x1000 } }
elseif not shares[":workram"] then
	sega[1], sega[2] = { ":nvram", 0x4000 }, { ":tileram", 0x8000 }
end
if shares[":segaic16road:roadram"] then
	sega[#sega + 1] = { ":segaic16road:roadram", 0x1000 }
	sega[#sega + 1] = os.getenv("KIT_BOARD") == "outrun" and { ":sprites#m_buffer", 0x1000 } or nil
end
for _, part in ipairs(sega) do  -- (a|b: MAME's versions name some differently, and the first that is there is meant)
	for name in type(part[1]) == "string" and part[1]:find("|", 1, true) and part[1]:gmatch("[^|]+") or function() end do
		if shares[name] or part[1]:sub(-#name) == name then
			part[1] = name
			break
		end
	end
end
for _, part in ipairs(places and {} or sega) do  -- (other boards of the family have more of some)
	part[2] = not part[3] and shares[part[1]] and shares[part[1]].size or part[2]
end
local formed = {}
-- "#2x400": the first of all that the machine's parts keep which has 400h words of two bytes, and "#2x400.2" the second. (Lua doesn't get at the
-- items of a chip that has a stroke in MAME's name for it, as the 053244/053245.)
local function itemOfForm(size, count, which)
	local form, left = size .. "x" .. count .. "." .. which, which
	if not formed[form] then
		for n = 0, 99999 do
			local it = emu.item(n)
			if it.size == 0 then break end
			left = left - (it.size == tonumber(size) and it.count == tonumber(count, 16) and 1 or 0)
			if left == 0 then
				formed[form] = it
				break
			end
		end
		assert(formed[form], "nothing in the machine has the form " .. form)
	end
	return formed[form]
end
local function words(name, size)
	if name == "pcr" then  -- (Taito's color chip keeps its RAM to itself)
		local ok, bytes = pcall(function() return emu.item((manager.machine.devices[":tc0110pcr"] or manager.machine.devices[":tc0110pcr_1"]).items["0/m_ram"]):read_block(0, size) end)
		return ok and bytes and #bytes == size and (bytes:gsub("(.)(.)", "%2%1")) or string.rep("\0", size)
	end
	if tostring(name):find("+:", 1, true) then  -- (several shares, one after the other)
		local all = {}
		for one in name:gmatch("[^+]+") do
			all[#all + 1] = shares[one] and words(one, shares[one].size) or ""
		end
		local bytes = table.concat(all):sub(1, size)
		return bytes .. string.rep("\0", size - #bytes)
	end
	local tag, item = tostring(name):match("^(.*)#(.*)$")
	if tag then  -- (what a chip keeps to itself, in words; where it is less than asked for, the rest counts as zeros)
		local width, count, which = item:match("^(%d)x(%x+)%.?(%d*)$")
		local ok, bytes = pcall(function()
			local it = width and itemOfForm(width, count, tonumber(which) or 1) or emu.item((assert(manager.machine.devices[tag].items["0/" .. item], "MAME's " .. tag .. " has no " .. item)))
			local there = math.min(size, it.size * it.count)
			return it:read_block(0, there) .. string.rep("\0", size - there)
		end)
		if not ok and tag ~= ":none" and not formed[name] then
			formed[name] = true
			print("nothing to compare: " .. tostring(bytes))
		end
		return ok and bytes and #bytes == size and (bytes:gsub("(.)(.)", "%2%1")) or string.rep("\0", size)
	end
	local whose, from = tostring(name):match("^(.+)@(%x+)$")  -- (":audiocpu@8000": what another processor sees from an address on)
	if whose or type(name) == "number" then
		local space = manager.machine.devices[whose or device .. ":maincpu"].spaces["program"]
		from = whose and tonumber(from, 16) or name
		local shift = math.max(space.shift, 0)  -- (a TMS34010 counts bits)
		local bytes = shift > 0 and space:read_range(from, from + (size << shift) - 1, 8, 1 << shift) or space:read_range(from, from + size - 1, 8)
		return device == "" and space.data_width > 8 and space.endianness ~= "little" and bytes or (bytes:gsub("(.)(.)", "%2%1"))  -- (a V70 has the low byte first, and so has arcrun a Z80's)
	end
	local whole, from = tostring(name):match("^(.*)%+(%x+)$")  -- (a part of one, from that byte on)
	from = tonumber(from or "0", 16)
	local share, w = shares[whole or name], {}
	if not share then
		local known = {}
		for tag in pairs(shares) do
			known[#known + 1] = tag
		end
		table.sort(known)
		error("MAME has no share " .. name .. ", but " .. table.concat(known, " "))
	end
	local order = share.bitwidth == 8 and share.endianness == "big" and "<I2I2I2I2" or ">I2I2I2I2"  -- (a 6809's bytes as a Z80's)
	local there = math.min(size, share.size - from)  -- (as much as is asked for, whatever the memory's own size)
	for i = 0, there // 8 - 1 do
		w[i + 1] = string.pack(order, share:read_u16(from + i * 8), share:read_u16(from + i * 8 + 2), share:read_u16(from + i * 8 + 4),
			share:read_u16(from + i * 8 + 6))
	end
	return table.concat(w) .. string.rep("\0", size - there // 8 * 8)
end
for _, part in ipairs(memory and places or {}) do  -- (so that a share that isn't there is told of before the first frame, and not at each)
	if type(part[1]) == "string" then
		words(part[1], 8)
	end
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
-- memory, and stays: colors from a PROM, or a chip's fixed table of what its colors look like. (Eight in all are a fixed table too, of the
-- colors that three wires make, which happen to be the same.)
for _, palette in pairs(manager.machine.palettes) do
	local unset = palette.entries > 8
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
-- $ARC_KEYS: what is pressed when, just as arcrun's -press has it, with spaces between: it is put on MAME's own ports, by its own word for
-- which way round each is. $ARC_KEYS_LAG: how many frames later than arcrun, or sooner.
local keys, lag, wires = {}, tonumber(os.getenv("ARC_KEYS_LAG") or "") or 0, nil
for what, from, to in (os.getenv("ARC_KEYS") or ""):gmatch("(%S+)@(%d+)-(%d+)") do
	keys[#keys + 1] = { what = what, from = tonumber(from) + lag, to = tonumber(to) + lag }
	local name, setting = what:match("^dip=([^/]+)/(.+)$")  -- (a DIP switch by its names, with _ for each space, from the start)
	for _, port in pairs(name and manager.machine.ioport.ports or {}) do
		for _, f in pairs(port.fields) do
			for value, words in pairs(f.type_class == "dipswitch" and f.name:gsub(" ", "_") == name and f.settings or {}) do
				if words:gsub(" ", "_") == setting then
					f.user_value = value
				end
			end
		end
	end
end
local function held(at)  -- by player, what is pressed in arcrun's frame `at`
	local all = {}
	for player = 1, 8 do
		all[player] = { lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0, turn = 0 }
	end
	for _, k in ipairs(keys) do
		if at >= k.from and at <= k.to then
			for key in k.what:gmatch("[^+]+") do
				local name, player = key:match("^([^:]+):(%d)$")
				name, player = name or key, all[tonumber(player or 1)]
				local what, n = name:match("^(%a+)=(%-?%d+)$")
				if what == "key" then
					all[1]["key" .. n] = true
				elseif what then
					player[what] = tonumber(n)
				else
					player[name] = true
				end
			end
		end
	end
	return all
end
local function nearest(x)
	return x < 0 and -math.floor(-x + 0.5) or math.floor(x + 0.5)
end
-- Sets whose guns are sticks to MAME
local GUNS = { "^alien3", "^jpark", "^othunder", "^spacegun" }
local function gunned()
	for _, name in ipairs(GUNS) do
		if manager.machine.system.name:match(name) then
			return true
		end
	end
	return false
end
local AXES = { AD_STICK_X = "x", PADDLE = "x", AD_STICK_Y = "y", PADDLE_V = "y", AD_STICK_Z = "z", PEDAL = "rt", PEDAL2 = "lt",
	TRACKBALL_X = "x", TRACKBALL_Y = "y", LIGHTGUN_X = "x", LIGHTGUN_Y = "y" }
local WAYS = { UP = "up", DOWN = "down", LEFT = "left", RIGHT = "right" }
-- A mahjong panel's keys behind A to N, by their numbers in sets.h
local PANEL = { KAN = 14, PON = 15, CHI = 16, REACH = 17, RON = 18, BET = 19, LAST_CHANCE = 20, SCORE = 21, DOUBLE_UP = 22, FLIP_FLOP = 23, BIG = 24, SMALL = 25 }
-- A gambling cabinet's keys: tools/mksets.py has them as the player's next buttons (where KIT_WIRES says nothing else), in the order of the ports and of the bits
local GAMBLES = { GAMBLE_PAYOUT = 1, GAMBLE_KEYIN = 1, GAMBLE_KEYOUT = 1, GAMBLE_BET = 1, GAMBLE_DEAL = 1, GAMBLE_TAKE = 1, GAMBLE_D_UP = 1, GAMBLE_HALF = 1,
	GAMBLE_HIGH = 1, GAMBLE_LOW = 1, GAMBLE_STAND = 1, POKER_CANCEL = 1, POKER_HOLD1 = 1, POKER_HOLD2 = 1, POKER_HOLD3 = 1, POKER_HOLD4 = 1, POKER_HOLD5 = 1,
	SLOT_STOP1 = 1, SLOT_STOP2 = 1, SLOT_STOP3 = 1, SLOT_STOP4 = 1 }
local function fields(port)  -- those in use, a bit at a time: port.fields is by name, and has one of two that share theirs
	local all, seen = {}, {}
	for n = 0, 31 do
		local f = port:field(1 << n)
		local key = f and f.mask .. " " .. f.type .. " " .. f.player
		if f and not seen[key] then
			seen[key] = true
			all[#all + 1] = f
		end
	end
	return all
end
-- KIT_WIRES: what arcrun -wires says of the set's buttons, for those that MAME has kinds of their own for, such as a gambling machine's
local named = {}
for line in io.lines(os.getenv("KIT_WIRES") or "/dev/null") do
	local tag, mask, player, what = line:match("^(%S+) (%x+) (%d+) (%a+%d*)$")
	if tag then
		named[tag .. " " .. mask] = { player = tonumber(player), what = what }
	end
end
local function numbered(io)  -- by a port's tag and a bit, the button that a key of GAMBLES is
	local tags, last, numbers = {}, {}, {}
	for tag in pairs(io.ports) do
		tags[#tags + 1] = tag
	end
	table.sort(tags)
	for turn = 1, 2 do                     -- (the buttons proper first)
		for _, tag in ipairs(tags) do
			for _, f in ipairs(fields(io.ports[tag])) do
				local ok, token = pcall(function() return io:input_type_to_token(f.type, f.player) end)
				local kind = ok and token:gsub("^P%d+_", "") or ""
				local n = tonumber(kind:match("^BUTTON(%d+)$") or "")
				if turn == 1 and n then
					last[f.player] = math.max(last[f.player] or 0, n)
				elseif turn == 2 and GAMBLES[kind] then
					last[f.player] = (last[f.player] or 0) + 1
					numbers[tag .. " " .. f.mask] = last[f.player]
				end
			end
		end
	end
	return numbers
end
local function wire()  -- every field that something is pressed on: a function from what is held to its value, nil to leave it alone
	local io, stick, counted = manager.machine.ioport, {}, false
	local keysOf, positions = numbered(manager.machine.ioport), {}
	wires = {}
	for _, chip in pairs(manager.machine.devices) do  -- (this one looks at its balls and dials between frames, so that they come a frame later)
		counted = counted or chip.shortname:match("^upd4701") ~= nil
	end
	for _, port in pairs(io.ports) do
		for _, f in ipairs(fields(port)) do
			local ok, token = pcall(function() return io:input_type_to_token(f.type, f.player) end)
			if ok and token:match("JOYSTICK") and not token:match("JOYSTICKRIGHT") then
				stick[f.player + 1] = true
			end
		end
	end
	for tag, port in pairs(io.ports) do
		for _, f in ipairs(fields(port)) do
			local ok, token = pcall(function() return io:input_type_to_token(f.type, f.player) end)
			if ok and token == "" and f.player > 0 then  -- (a start on the other side of a table)
				token = io:input_type_to_token(f.type, 0)
				token = token:match("^START%d") and token or ""
			end
			local player, value, analog = f.player + 1, nil, false
			local kind = ok and token:gsub("^P%d+_", "") or ""
			local number = tonumber(kind:match("%d+$") or "")
			if kind:match("^COIN%d") or kind:match("^START%d") then
				local key = kind:match("^COIN") and "coin" or "start"
				value = function(all) return all[number] and all[number][key] end
			elseif kind == "START" then  -- (what a console's start is to MAME, and that of a few boards)
				value = function(all) return all[player].start end
			elseif kind:match("^BUTTON%d") then
				value = function(all) return all[player]["b" .. number] end
			elseif kind:match("^MAHJONG_") then
				local named = kind:sub(9)
				local key = "key" .. (#named == 1 and named:byte() - 65 or PANEL[named] or "")
				value = function(all) return all[1][key] end
			elseif GAMBLES[kind] then
				local key = "b" .. keysOf[tag .. " " .. f.mask]
				value = function(all) return all[player][key] end
			elseif kind == "POSITIONAL" then
				-- A switch that goes round. MAME takes what is set for the whole port, after its table of what each position reads as (which can't be
				-- asked for: where there is a bit for each position, that one is low), so the port's other bits are put in, too.
				local turned, rest, step = 0, port:read() & ~f.mask, f.mask & -f.mask
				local lines = f.mask // step >= (1 << f.maxvalue) - 1
				analog, positions[port] = true, {}
				value = function(all)
					turned = turned + all[player].turn
					local at = (f.analog_reverse and -turned or turned) % f.maxvalue
					local whole = rest
					for _, other in ipairs(positions[port]) do
						whole = other.value(all) and whole ~ other.field.mask or whole
					end
					return turned ~= 0 and (whole | (lines and ~(1 << at) or at) * step & f.mask) or nil
				end
			elseif kind:match("^SERVICE%d") then  -- (those after the first that arqCADE has a name for, too)
				local named = number > 1 and not f.name:match("^Service")
				value = function(all) return all[1]["service" .. (named and number or "")] end
			elseif kind == "SERVICE" then
				value = function(all) return all[1].test end
			elseif kind == "SELECT" then
				value = function(all) return all[player].select end
			elseif kind:match("^JOYSTICKRIGHT_") then
				local down, less = kind:match("UP") or kind:match("DOWN"), kind:match("UP") or kind:match("LEFT")
				value = function(all)
					local at = all[player][down and "ry" or "rx"]
					return less and at < -12000 or not less and at > 12000
				end
			elseif kind:match("^JOYSTICK") then
				local key = WAYS[kind:match("_(%a+)$")]
				value = function(all) return all[player][key] end
			elseif AXES[kind] or kind:match("^DIAL") then
				analog = true
				local least, most_, rest, back = f.minvalue, f.maxvalue, f.defvalue, f.analog_reverse
				local gun = kind:match("^LIGHTGUN") or (kind:match("^AD_STICK") and gunned())
				local rolled, last, axis = 0, 0, AXES[kind]
				local function pushed(p)
					local less, more, side = axis == "x" and "left" or "up", axis == "x" and "right" or "down", stick[player] and "r" or "l"
					return side == "l" and (p[less] and -32767 or p[more] and 32767) or p[side .. axis]
				end
				value = function(all)
					local p = all[player]
					if not p then
						return nil
					elseif gun then
						local at = p["g" .. axis]
						if not at then
							return nil
						end
						local from, to, size = back and most_ or least, back and least or most_, math.abs(f.crosshair_scale or 1)
						local off = nearest((f.crosshair_offset or 0) * (to - from))
						if size ~= 0 and size ~= 1 then  -- (the picture shows less than all that it can read, or more: as tools/mksets.py has it)
							to, off = from + nearest((to - from) / size), nearest(off / size)
						end
						return math.max(0, math.min(f.mask, from - off + nearest((to - from) * (at + 32767) / 65534)))
					elseif kind:match("^DIAL") or kind:match("^TRACKBALL") then
						local far = kind:match("^DIAL") and p.turn * 256 or pushed(p) * 10
						rolled = rolled + (kind:match("^DIAL") and far or far < 0 and -(-far // 128) or far // 128)
						if rolled == 0 then  -- (once a value is set MAME gives it as the whole port's, and the switches beside it read as zeros)
							return nil
						end
						local n = rolled >> 8
						n = f.analog_reset and (back and last - n or n - last) or back and ~n or n
						last = rolled >> 8
						return n & f.mask
					end
					local at = (axis == "rt" or axis == "lt") and p[axis] or axis == "z" and p[stick[player] and "rt" or "lt"] or pushed(p)
					if at == 0 then
						return nil
					elseif axis == "rt" or axis == "lt" then
						return back and most_ - (most_ - least) * at // 32767 or least + (most_ - least) * at // 32767
					end
					rest = (rest == least or rest == most_) and least + (most_ - least + 1) // 2 or rest
					at = back and -at or at
					return math.floor(rest + (at < 0 and at * (rest - least) or at * (most_ - rest)) / 32767 + 0.5)
				end
			end
			local own = named[tag:gsub("^:", "") .. " " .. string.format("%x", f.mask)]
			if own and (not value or GAMBLES[kind]) then
				value = function(all) return all[own.player] and all[own.player][own.what] end
			end
			if value then
				wires[#wires + 1] = { field = f, value = value, analog = analog, late = not analog or counted and (kind:match("^DIAL") or kind:match("^TRACKBALL")), port = port }
			end
		end
	end
	for _, w in ipairs(wires) do
		if positions[w.port] and not w.analog then
			table.insert(positions[w.port], w)
		end
	end
end
local function press()  -- after picture `count`: MAME has a switch's change a frame later than an analog value's
	if #keys == 0 then
		return
	elseif not wires then
		wire()
	end
	for _, k in ipairs(keys) do
		if k.what == "reset" and k.from == count + 1 then
			manager.machine:soft_reset()
		end
	end
	local soon, later = held(count + 1), held(count + 2)
	for _, w in ipairs(wires) do
		local v = w.value(w.late and later or soon)
		if w.analog and v then
			w.field:set_value(v)
		elseif w.analog then
			w.field:clear_value()
		else
			w.field:set_value(v and 1 or 0)
		end
	end
end
local function joined(left, right)  -- KIT_VIEW=screens: two screens' own dots side by side, where a view of MAME's has a dark column between them
	local a, width, height = left:pixels()
	local b, w = right:pixels()
	local rows = {}
	for y = 0, height - 1 do
		rows[y + 1] = a:sub(y * width * 4 + 1, (y + 1) * width * 4) .. b:sub(y * w * 4 + 1, (y + 1) * w * 4)
	end
	return table.concat(rows), width + w, height
end
local function frame()
	if count < most then
		local screen = manager.machine.screens[device .. ":screen"] or manager.machine.screens[":lscreen"] or manager.machine.screens[":screen.0"] or manager.machine.screens:at(1)
		if snap == nil then
			local ok, width, height = pcall(function() return video:snapshot_size() end)
			if (os.getenv("KIT_VIEW") or "") ~= "" or screen.screen_type == "vector" then  -- (all of the screens: the size is what MAME was asked for; or lines, which it draws at 640x480)
				screen = { width = width, height = height }
				views = screen
			end
			if not views then  -- (some of MAME's machines stretch their picture over black edges)
				screen.container.xscale, screen.container.yscale, screen.container.xoffset, screen.container.yoffset = 1, 1, 0, 0
			end
			snap = ok and width == screen.width and height == screen.height
			if not snap then
				print("pictures are the screen's own: a snapshot would be " .. tostring(width) .. "x" .. tostring(height) .. ", and it is " .. screen.width .. "x" .. screen.height)
			end
		end
		screen = views or screen
		if os.getenv("KIT_VIEW") == "screens" then
			out:write(fitted(joined(manager.machine.screens[":lscreen"] or manager.machine.screens:at(1), manager.machine.screens[":rscreen"] or manager.machine.screens:at(2))))
		else
			out:write(fitted(snap and video:snapshot_pixels() or (screen:pixels()), screen.width, screen.height))
		end
		if memory and (shares[device .. ":textram"] or shares[":ysprites"] or shares[":share1"] or shares[":mainpcb:videoram"] or os.getenv("KIT_PLACES")) then
			for _, s in ipairs(sega) do
				memory:write(words(s[1], s[2]), string.rep("\0", (s.all or s[2]) - s[2]))
			end
		elseif memory then
			local space = manager.machine.devices[":maincpu"].spaces["program"]
			memory:write(space:read_range(0xFF0000, 0xFFFFFF, 8), space:read_range(0x900000, 0x92FFFF, 8), registers("cps_a_regs"), registers("cps_b_regs"))
		end
		count = count + 1
		press()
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
-- $KIT_SLICES: MAME lets one processor run for a while and then the next, on some boards for hundreds of instructions, so that one sees late what
-- another did. A timer of our own cuts that to so many turns a second.
local slices = tonumber(os.getenv("KIT_SLICES") or "")
if slices then
	print(coroutine.resume(coroutine.create(function()
		while true do
			emu.wait(1 / slices)
		end
	end)))
end
