-- Ours: the About screen (the original credits scroller) is removed and the
-- menu no longer has its button; anything that still opens it goes straight
-- back to the menu.
function tick()
	Command("game.menu")
end
