/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* 2.3 Ubuntu Touch: Open / Save / folder / name windows drawn by Q-LiM itself (there is no zenity there) - the same
 * calls as Windows (win/compat.h) and Android. 0 = OK, 1 = cancelled. */
#ifndef QLIM_DIALOGS_INAPP_H
#define QLIM_DIALOGS_INAPP_H
int qw_dlg_open_file(const char *title, const char *start_dir, const char *filter_name, const char *filter_ext,
                     char *out, int out_size);
int qw_dlg_save_file(const char *title, const char *start_path, const char *filter_name, const char *filter_ext,
                     char *out, int out_size);
int qw_dlg_folder(const char *title, const char *start_dir, char *out, int out_size);
int qw_dlg_text(const char *title, const char *prompt, const char *initial, char *out, int out_size);
#endif
