/*
 * PiZXNU: a renderer that does nothing.
 *
 * libGFXShared of iOS 4.2.1 keeps what the contexts of a group share, for the
 * engines that Apple made. It wants a renderer for that, and OpenGLES.framework
 * makes no context without. Our engine (engine.c) keeps all of it in Mesa, so
 * here are only the names that libGFXShared looks for, in the file where it
 * looks: GLRendererFloatPi.bundle/GLRendererFloatPi in the framework's folder.
 */
#include "renderer.h"

#define EXPORT		__attribute__((visibility("default")))
#define NOTHING(name)	EXPORT int name(void) { return 0; }

EXPORT int
gldGetVersion(int *major, int *minor, int *build, unsigned *id)
{
	*major = 3;
	*minor = 1;
	*build = 0;
	*id = RENDERER_ID;
	return 1;
}

EXPORT int
gldCreateShared(void **shared, unsigned displays)
{
	static int one;

	(void)displays;
	*shared = &one;
	return 0;
}

NOTHING(gldInitializeLibrary) NOTHING(gldTerminateLibrary)
NOTHING(gldGetRendererInfo) NOTHING(gldChoosePixelFormat)
NOTHING(gldDestroyPixelFormat) NOTHING(gldDestroyShared)
NOTHING(gldCreateContext) NOTHING(gldReclaimContext)
NOTHING(gldDestroyContext) NOTHING(gldAttachDrawable) NOTHING(gldInitDispatch)
NOTHING(gldUpdateDispatch) NOTHING(gldUpdateFramebuffers)
NOTHING(gldGetString) NOTHING(gldGetError) NOTHING(gldSetInteger)
NOTHING(gldGetInteger) NOTHING(gldReadPixels) NOTHING(gldFlush)
NOTHING(gldFinish) NOTHING(gldTestObject) NOTHING(gldFlushObject)
NOTHING(gldFinishObject) NOTHING(gldWaitObject) NOTHING(gldCreateTexture)
NOTHING(gldIsTextureResident) NOTHING(gldModifyTexture)
NOTHING(gldGenerateTexMipmaps) NOTHING(gldLoadTexture)
NOTHING(gldUnbindTexture) NOTHING(gldReclaimTexture)
NOTHING(gldDestroyTexture) NOTHING(gldCopyTexSubImage)
NOTHING(gldModifyTexSubImage) NOTHING(gldGetTextureLevelInfo)
NOTHING(gldGetTextureLevelImage) NOTHING(gldCreateBuffer)
NOTHING(gldBufferSubData) NOTHING(gldLoadBuffer) NOTHING(gldFlushBuffer)
NOTHING(gldPageoffBuffer) NOTHING(gldUnbindBuffer) NOTHING(gldReclaimBuffer)
NOTHING(gldDestroyBuffer) NOTHING(gldGetMemoryPlugin)
NOTHING(gldSetMemoryPlugin) NOTHING(gldTestMemoryPlugin)
NOTHING(gldFlushMemoryPlugin) NOTHING(gldDestroyMemoryPlugin)
NOTHING(gldCreateFramebuffer) NOTHING(gldLoadFramebuffer)
NOTHING(gldUnbindFramebuffer) NOTHING(gldReclaimFramebuffer)
NOTHING(gldDestroyFramebuffer) NOTHING(gldCreatePipelineProgram)
NOTHING(gldGetPipelineProgramInfo) NOTHING(gldModifyPipelineProgram)
NOTHING(gldUnbindPipelineProgram) NOTHING(gldDestroyPipelineProgram)
NOTHING(gldCreateProgram) NOTHING(gldDestroyProgram)
NOTHING(gldCreateVertexArray) NOTHING(gldModifyVertexArray)
NOTHING(gldFlushVertexArray) NOTHING(gldUnbindVertexArray)
NOTHING(gldReclaimVertexArray) NOTHING(gldDestroyVertexArray)
NOTHING(gldCreateFence) NOTHING(gldSetFence) NOTHING(gldDestroyFence)
NOTHING(gldCreateQuery) NOTHING(gldModifyQuery) NOTHING(gldGetQueryInfo)
NOTHING(gldDestroyQuery) NOTHING(gldObjectPurgeable)
NOTHING(gldObjectUnpurgeable) NOTHING(gldCreateComputeContext)
NOTHING(gldDestroyComputeContext) NOTHING(gldDiscardFramebuffer)
