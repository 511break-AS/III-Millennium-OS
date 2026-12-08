// Third-Millennium Operating System - configuration files (config.c)
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)

#ifndef CONFIG_H
#define CONFIG_H

#define CONFIG_DIR          "/system/config"
#define CONFIG_MACHINES_DIR "/system/config/machines"
#define CONFIG_SYSTEM_FILE  "/system/config/system.conf"

#define CONFIG_SYSTEM  0                 // every computer
#define CONFIG_MACHINE 1                 // this computer only

void machine_detect(void);               // at boot: maker and model from SMBIOS
const char* machine_config_file(void);
const char* machine_description(void);   // "ASUSTeK Computer INC. 1015PEM"
const char* config_file(int scope);

// The value of key (1 if found) and changing it (1 if written)
int config_get(int scope, const char* key, char* out, int max);
int config_set(int scope, const char* key, const char* value);

#endif
