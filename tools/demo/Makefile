# PC preview of the demo (see preview.c)
D := ../../app/demo
preview: preview.c $(D)/scenes.c $(D)/gfx.c $(D)/synth.c $(wildcard $(D)/*.h)
	$(CC) -O2 -Wall -Wno-unused-function -o $@ preview.c $(D)/scenes.c $(D)/gfx.c $(D)/synth.c -lm
