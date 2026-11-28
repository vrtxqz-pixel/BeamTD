-- Ours: the engine's splash.lua with the game's name changed (the line is not shown: showPreview stays false).
function init()
	showPreview = false
	t = 0
	showLogo = 0
	showText = 0
	done = true
	previewAlpha = 0
	previewTime = 0
	splashTime = 0
end


function tick()
	if UiIsMousePressed() or t > splashTime then
		if not done then
			done = true
		end
	end
end


function drawPreview()
	UiColor(0,0,0, previewAlpha)
	UiRect(UiWidth(), UiHeight())

	UiColor(1,1,1, previewAlpha)
	UiFont("font/regular.ttf", 26)
	UiTranslate(UiCenter(), UiMiddle())
	UiAlign("center middle")
	UiText("This is a performance test version of Breakdown\nand does not reflect the final state of the game.")
end


function drawLogo()
	UiPush()
		t = t + GetTimeStep()

		if t > 0.5 and showText==0 then
			SetValue("showText", 1, "bounce", 0.5)
		end

		UiColor(1,1,1)
		UiRect(UiWidth(), UiHeight())

		UiAlign("center middle")
		UiTranslate(UiCenter(), UiMiddle())
		UiScale(1, showText)
		UiImage("splash/tuxedolabs.png")
	UiPop()
end


function drawAll()
	splashTime = 4
	UiPush()
		t = t + GetTimeStep()

		if t > 0.5 and showLogo==0 then
			SetValue("showLogo", 1, "easeout", 1.0)
			UiSound("splash/zoom.ogg")
		end

		if t > 1.7 and showText==0 then
			SetValue("showText", 1, "bounce", 0.5)
			UiSound("splash/plop.ogg")
		end

		UiColor(1,1,1)
		UiRect(UiWidth(), UiHeight())

		UiAlign("center middle")
		UiTranslate(UiCenter(), UiMiddle())

		UiPush()
			UiTranslate(0, -50*showText)
			UiScale(showLogo)
			UiRotate((1-showLogo)*40)
			UiColor(1,1,1,showLogo)
			UiImage("splash/logo.png")
		UiPop()
	
		UiTranslate(0, 80)
		UiScale(1, showText)
		UiImage("splash/tuxedolabs.png")
	UiPop()
end


function draw()
	drawLogo()

	if done then
		if showPreview then
			if previewAlpha == 0 then
				SetValue("previewAlpha", 1, "linear", 0.1)
			end
			drawPreview()
			previewTime = previewTime + GetTimeStep()
			if previewTime > 5 then
				Command("game.menu")
			end
		else
			Command("game.menu")
		end
	end
end

