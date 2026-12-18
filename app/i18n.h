/*
 * i18n.h - English / French user interface.
 *
 * Every user-visible string is written in both languages, side by side:
 *     TR("Paramètres", "Settings")
 * French first, English second. TR() picks one at run time from
 * settings.lang, so it can be used anywhere a string is expected, but not in a
 * static initializer: tables keep two columns (see tz.c) or a pair of arrays.
 *
 * The language is chosen in Settings > Language; changing it restarts the UI
 * (hw_restart_ui), so pages never have to be rebuilt in place.
 * Adding a language: turn TR() into a lookup on settings.lang (see CLAUDE.md).
 */
#ifndef I18N_H
#define I18N_H
#include "hw.h"

#define LANG_EN 0
#define LANG_FR 1

#define TR(fr, en)  (settings.lang == LANG_FR ? (fr) : (en))
#define LANG_IS_FR  (settings.lang == LANG_FR)

#endif
