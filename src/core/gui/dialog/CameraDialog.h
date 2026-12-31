#pragma once

#include <functional>

#include <gtk/gtk.h>

void showCameraDialog(GtkWindow* parent, std::function<void(GdkPixbuf*)> insert);
