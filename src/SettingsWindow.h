// The "DocxReader Settings" dialog: the Windows plugin's nine checkboxes.
#pragma once
#include "document.h"

// Shows the dialog modally. Returns true when the user pressed OK, with
// `options` updated.
bool docx_show_settings(docx::Options& options);
