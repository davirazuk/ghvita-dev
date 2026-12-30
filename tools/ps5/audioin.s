# Import stub for libSceAudioIn (not in the pinned payload SDK). tools/ps5/build.py
# assembles and links this into a shared object named libSceAudioIn.so with SONAME
# libSceAudioIn.sprx, copies the SDK stubs' shape: only the dynamic symbols and the
# SONAME matter to the native tool, which turns each call into a NID import.
	.text
	.globl sceAudioInInit
	.type sceAudioInInit,@function
sceAudioInInit:
	.globl sceAudioInOpen
	.type sceAudioInOpen,@function
sceAudioInOpen:
	.globl sceAudioInInput
	.type sceAudioInInput,@function
sceAudioInInput:
	.globl sceAudioInGetSilentState
	.type sceAudioInGetSilentState,@function
sceAudioInGetSilentState:
	.globl sceAudioInClose
	.type sceAudioInClose,@function
sceAudioInClose:
	ret
