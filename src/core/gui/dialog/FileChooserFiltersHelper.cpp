#include "FileChooserFiltersHelper.h"

#include <string>

#include <gdk-pixbuf/gdk-pixbuf.h>

#include "util/i18n.h"
#include "util/raii/GObjectSPtr.h"

namespace xoj {
void addFilterAllFiles(GListStore* filters) {
    xoj::util::GObjectSPtr<GtkFileFilter> filter(gtk_file_filter_new(), xoj::util::adopt);
    gtk_file_filter_set_name(filter.get(), _("All files"));
    gtk_file_filter_add_pattern(filter.get(), "*");
    g_list_store_append(filters, filter.get());
}

void addFilterSupported(GListStore* filters) {
    xoj::util::GObjectSPtr<GtkFileFilter> filter(gtk_file_filter_new(), xoj::util::adopt);
    gtk_file_filter_set_name(filter.get(), _("Supported files"));
#ifndef _WIN32
    gtk_file_filter_add_mime_type(filter.get(), FileTypes::XOJ.mimetype);
    gtk_file_filter_add_mime_type(filter.get(), FileTypes::XOPP.mimetype);
    gtk_file_filter_add_mime_type(filter.get(), FileTypes::XOPT.mimetype);
    gtk_file_filter_add_mime_type(filter.get(), FileTypes::PDF.mimetype);
#else
    gtk_file_filter_add_suffix(filter.get(), FileTypes::XOJ.extension);
    gtk_file_filter_add_suffix(filter.get(), FileTypes::XOPP.extension);
    gtk_file_filter_add_suffix(filter.get(), FileTypes::XOPT.extension);
    gtk_file_filter_add_suffix(filter.get(), FileTypes::PDF.extension);
#endif
    gtk_file_filter_add_suffix(filter.get(), "moj");  // MrWriter
    g_list_store_append(filters, filter.get());
}

void addFilterForFile(GListStore* filters, const FileType& f) {
    xoj::util::GObjectSPtr<GtkFileFilter> filter(gtk_file_filter_new(), xoj::util::adopt);
    gtk_file_filter_set_name(filter.get(), fetch_translation(f.description));
#ifndef _WIN32
    gtk_file_filter_add_mime_type(filter.get(), f.mimetype);
#else
    gtk_file_filter_add_suffix(filter.get(), f.extension);
#endif
    g_list_store_append(filters, filter.get());
}

void addFilterImages(GListStore* filters) {
    xoj::util::GObjectSPtr<GtkFileFilter> filter(gtk_file_filter_new(), xoj::util::adopt);
    gtk_file_filter_set_name(filter.get(), _("Image files"));
    GSList* formats = gdk_pixbuf_get_formats();
    for (GSList* l = formats; l != nullptr; l = l->next) {
        auto* fmt = static_cast<GdkPixbufFormat*>(l->data);
#ifndef _WIN32
        gchar** mimeTypes = gdk_pixbuf_format_get_mime_types(fmt);
        for (gchar** m = mimeTypes; m && *m; ++m) {
            gtk_file_filter_add_mime_type(filter.get(), *m);
        }
        g_strfreev(mimeTypes);
#else
        gchar** extensions = gdk_pixbuf_format_get_extensions(fmt);
        for (gchar** ext = extensions; ext && *ext; ++ext) {
            gtk_file_filter_add_suffix(filter.get(), *ext);
        }
        g_strfreev(extensions);
#endif
    }
    g_slist_free(formats);
    g_list_store_append(filters, filter.get());
}

void addFilterTex(GListStore* filters) {
    xoj::util::GObjectSPtr<GtkFileFilter> filter(gtk_file_filter_new(), xoj::util::adopt);
    gtk_file_filter_set_name(filter.get(), _("Latex files"));
#ifndef _WIN32
    gtk_file_filter_add_mime_type(filter.get(), "application/x-latex");
    gtk_file_filter_add_mime_type(filter.get(), "text/x-tex");
#else
    gtk_file_filter_add_suffix(filter.get(), "tex");
#endif
    g_list_store_append(filters, filter.get());
}
};  // namespace xoj
