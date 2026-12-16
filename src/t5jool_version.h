// t5jool_version.h - versione di T5Jool: unica fonte, letta anche da android/app/build.gradle e tools/linux/package.sh.
// Per una nuova release: aumentare T5JOOL_VERSION e T5JOOL_VERSION_CODE (Android rifiuta gli aggiornamenti con lo stesso codice).
#pragma once
#define T5JOOL_VERSION "0.23-alpha"
#define T5JOOL_VERSION_CODE 25
// Directory T5Jool della lista server online (tools/directory/t5jool_directory.py), "IPv4:porta UDP";
// affianca quella di OpenBLOPS (bo1_directory). "" = solo OpenBLOPS. Senza ricompilare: +set bo1_directory2 IP:porta.
#define T5JOOL_DIRECTORY "187.126.23.39:3076"
