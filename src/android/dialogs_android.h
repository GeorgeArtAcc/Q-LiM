/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: the system's own windows instead of zenity - the same calls as the Windows version (win/compat.h).
 * 0 = OK, 1 = cancelled. Results are paths with '/'. */
#ifndef QLIM_DIALOGS_ANDROID_H
#define QLIM_DIALOGS_ANDROID_H
#include <stdbool.h>
int qw_dlg_open_file(const char *title, const char *start_dir, const char *filter_name, const char *filter_ext,
                     char *out, int out_size);
int qw_dlg_save_file(const char *title, const char *start_path, const char *filter_name, const char *filter_ext,
                     char *out, int out_size);
int qw_dlg_folder(const char *title, const char *start_dir, char *out, int out_size);
int qw_dlg_text(const char *title, const char *prompt, const char *initial, char *out, int out_size);
bool qa_has_all_files(void);
void qa_ask_all_files(void);     /* opens Android's "All files access" page and waits until the user is back */
#endif
