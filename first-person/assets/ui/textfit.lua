-- Ours: fitting text into a width (the current font), for any screen.

-- text cut to fit w, with "..." when cut.
function textFit(text, w)
	text = tostring(text)
	if UiGetTextSize(text) <= w then return text end
	while #text > 1 and UiGetTextSize(text .. "...") > w do text = text:sub(1, -2) end
	return text .. "..."
end

-- Splits text into lines no wider than w.
function textWrap(text, w)
	local lines, cur = {}, ""
	for word in tostring(text):gmatch("%S+") do
		local try = cur == "" and word or (cur .. " " .. word)
		if cur ~= "" and UiGetTextSize(try) > w then
			lines[#lines + 1] = cur
			cur = word
		else
			cur = try
		end
	end
	if cur ~= "" then lines[#lines + 1] = cur end
	return lines
end
