#pragma once

#include <adwaita.h>

G_BEGIN_DECLS

#define FR_TYPE_APPLICATION (fr_application_get_type ())

G_DECLARE_FINAL_TYPE (FrApplication, fr_application, FR, APPLICATION,
                      AdwApplication)

GtkApplication *fr_application_new (void);

G_END_DECLS
