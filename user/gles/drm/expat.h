/* PiZXNU: for v3d_decoder.c, which only VC4_DEBUG=cl uses. Always fails. */
#ifndef _EXPAT_H_
#define _EXPAT_H_
typedef void *XML_Parser;
typedef char XML_Char;
#define XML_ParserCreate(e)	((XML_Parser)0)
#define XML_SetUserData(p, d)	((void)(d))
#define XML_SetElementHandler(p, a, b)	((void)(a), (void)(b))
#define XML_SetCharacterDataHandler(p, a)	((void)(a))
#define XML_GetBuffer(p, n)	((void *)0)
#define XML_ParseBuffer(p, n, last)	0
#define XML_GetCurrentLineNumber(p)	0L
#define XML_GetCurrentColumnNumber(p)	0L
#define XML_GetCurrentByteIndex(p)	0L
#define XML_GetErrorCode(p)	0
#define XML_ErrorString(e)	"no XML parser"
#define XML_ParserFree(p)	((void)0)
#endif
