/* am-tcc/config.h - tcc on Third-Millennium OS (instead of ./configure) */
#ifndef ANTEM_CONFIG_H
#define ANTEM_CONFIG_H

#define TCC_VERSION "0.9.27"
#define TCC_ANTEM 1                 /* see tcc.h: no -run */
#define TCC_TARGET_I386 1
#define CONFIG_TCC_STATIC 1         /* no dlopen */
#define ONE_SOURCE 1

/* where the system keeps tcc's files (antem_tcc.c passes them itself) */
#define CONFIG_TCCDIR "/system/lib/tcc"
#define CONFIG_TCC_SYSINCLUDEPATHS "{B}/include:/system/include"
#define CONFIG_TCC_LIBPATHS "{B}"
#define CONFIG_TCC_CRTPREFIX "{B}"

#endif
