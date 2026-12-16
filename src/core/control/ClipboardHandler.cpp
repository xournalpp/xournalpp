#include "ClipboardHandler.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <set>  // for multiset
#include <string_view>
#include <utility>  // for move
#include <vector>

#include <cairo-svg.h>  // for cairo_svg_surface_create_for_stream
#include <cairo.h>      // for cairo_create, cairo_recording_surface_create
#include <gio/gio.h>
#include <glib-object.h>  // for g_object_unref, g_signal_connect

#include "control/tools/EditSelection.h"          // for EditSelection
#include "model/Element.h"                        // for Element, ELEMENT_TEXT
#include "model/Image.h"                          // for Image
#include "model/ImageCodec.h"                     // for probeEncodedImage, supportedClipboardImageMimes
#include "model/Text.h"                           // for Text
#include "util/GtkUtil.h"                         // for cairoSurfaceToGdkTexture
#include "util/Util.h"                            // for DPI_NORMALIZATION_FACTOR
#include "util/XojMsgBox.h"                       // for XojMsgBox
#include "util/i18n.h"                            // for _
#include "util/serializing/BinObjectEncoding.h"   // for BinObjectEncoding
#include "util/serializing/ObjectInputStream.h"   // for ObjectInputStream
#include "util/serializing/ObjectOutputStream.h"  // for ObjectOutputStream
#include "view/ElementContainerView.h"            // for ElementContainerView
#include "view/View.h"                            // for Context

#include "config.h"  // for PROJECT_STRING

using std::string;

namespace {

constexpr const char* MIME_XOURNAL = "application/xournal";
constexpr const char* MIME_PNG = "image/png";
constexpr const char* MIME_SVG = "image/svg";
constexpr const char* MIME_SVG_XML = "image/svg+xml";
constexpr const char* MIME_TEXT_UTF8 = "text/plain;charset=utf-8";
constexpr const char* MIME_TEXT_PLAIN = "text/plain";

auto svgWriteFunction(void* closure, const unsigned char* data, unsigned int length) -> cairo_status_t {
    auto* str = static_cast<GString*>(closure);
    g_string_append_len(str, reinterpret_cast<const gchar*>(data), length);
    return CAIRO_STATUS_SUCCESS;
}

struct ClipboardProviderData {
    GBytes* xournalBytes = nullptr;
    string text;
    cairo_surface_t* recordingSurface = nullptr;
    double width = 0.0;
    double height = 0.0;
    string nativeImageMime;
    std::shared_ptr<const std::string> nativeImageData;

    xoj::util::GObjectSPtr<GdkTexture> cachedTexture;
    GBytes* cachedPngBytes = nullptr;
    GBytes* cachedSvgBytes = nullptr;

    ClipboardProviderData(GBytes* xournalBytes, string text, cairo_surface_t* recordingSurface, double width,
                          double height, string nativeImageMime = {},
                          std::shared_ptr<const std::string> nativeImageData = {}):
            xournalBytes(xournalBytes),
            text(std::move(text)),
            recordingSurface(recordingSurface),
            width(width),
            height(height),
            nativeImageMime(std::move(nativeImageMime)),
            nativeImageData(std::move(nativeImageData)) {}

    ~ClipboardProviderData() {
        if (xournalBytes) {
            g_bytes_unref(xournalBytes);
        }
        if (recordingSurface) {
            cairo_surface_destroy(recordingSurface);
        }
        if (cachedPngBytes) {
            g_bytes_unref(cachedPngBytes);
        }
        if (cachedSvgBytes) {
            g_bytes_unref(cachedSvgBytes);
        }
    }

    auto ensureTexture() -> GdkTexture* {
        if (cachedTexture) {
            return cachedTexture.get();
        }
        if (!recordingSurface) {
            return nullptr;
        }

        // Render at 300 dpi, but never create a gigantic image (huge selections would exhaust memory)
        constexpr double MAX_SIDE_PX = 8192.0;
        constexpr double MAX_TOTAL_PX = 40e6;
        double dpiFactor = 1.0 / Util::DPI_NORMALIZATION_FACTOR * 300.0;
        if (width > 0.0 && height > 0.0) {
            dpiFactor = std::min(
                    {dpiFactor, MAX_SIDE_PX / std::max(width, height), std::sqrt(MAX_TOTAL_PX / (width * height))});
        }
        const int pxWidth = std::clamp(static_cast<int>(width * dpiFactor), 1, static_cast<int>(MAX_SIDE_PX));
        const int pxHeight = std::clamp(static_cast<int>(height * dpiFactor), 1, static_cast<int>(MAX_SIDE_PX));

        cairo_surface_t* surfacePng = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pxWidth, pxHeight);
        if (cairo_surface_status(surfacePng) != CAIRO_STATUS_SUCCESS) {
            g_warning("Could not allocate a %dx%d image for the clipboard: %s", pxWidth, pxHeight,
                      cairo_status_to_string(cairo_surface_status(surfacePng)));
            cairo_surface_destroy(surfacePng);
            return nullptr;
        }
        cairo_t* crPng = cairo_create(surfacePng);
        cairo_scale(crPng, dpiFactor, dpiFactor);
        cairo_set_source_surface(crPng, recordingSurface, 0.0, 0.0);
        cairo_paint(crPng);
        cairo_destroy(crPng);

        cachedTexture = xoj::util::gtk::cairoSurfaceToGdkTexture(surfacePng);
        cairo_surface_destroy(surfacePng);

        return cachedTexture.get();
    }

    auto ensurePngBytes() -> GBytes* {
        if (cachedPngBytes) {
            return cachedPngBytes;
        }
        if (GdkTexture* tex = ensureTexture()) {
            cachedPngBytes = gdk_texture_save_to_png_bytes(tex);
        }
        return cachedPngBytes;
    }

    auto ensureSvgBytes() -> GBytes* {
        if (cachedSvgBytes) {
            return cachedSvgBytes;
        }
        if (!recordingSurface) {
            return nullptr;
        }

        GString* svgString = g_string_sized_new(65536);
        cairo_surface_t* surfaceSvg = cairo_svg_surface_create_for_stream(svgWriteFunction, svgString, width, height);
        cairo_t* crSvg = cairo_create(surfaceSvg);
        cairo_set_source_surface(crSvg, recordingSurface, 0.0, 0.0);
        cairo_paint(crSvg);
        cairo_destroy(crSvg);
        cairo_surface_finish(surfaceSvg);
        cairo_surface_destroy(surfaceSvg);

        const gsize len = svgString->len;
        gchar* raw = g_string_free(svgString, false);
        cachedSvgBytes = g_bytes_new_take(raw, len);
        return cachedSvgBytes;
    }
};

struct _XojClipboardContentProvider {
    GdkContentProvider parent_instance;
    ClipboardProviderData* data;
};

struct _XojClipboardContentProviderClass {
    GdkContentProviderClass parent_class;
};

using XojClipboardContentProvider = _XojClipboardContentProvider;
using XojClipboardContentProviderClass = _XojClipboardContentProviderClass;

G_DEFINE_TYPE(XojClipboardContentProvider, xoj_clipboard_content_provider, GDK_TYPE_CONTENT_PROVIDER)

auto xoj_clipboard_content_provider_ref_formats(GdkContentProvider* provider) -> GdkContentFormats* {
    auto* self = reinterpret_cast<XojClipboardContentProvider*>(provider);
    GdkContentFormatsBuilder* builder = gdk_content_formats_builder_new();

    gdk_content_formats_builder_add_mime_type(builder, MIME_XOURNAL);

    if (self->data && !self->data->nativeImageMime.empty() && self->data->nativeImageData &&
        !self->data->nativeImageData->empty()) {
        gdk_content_formats_builder_add_mime_type(builder, self->data->nativeImageMime.c_str());
    }

    gdk_content_formats_builder_add_gtype(builder, GDK_TYPE_TEXTURE);
    if (!self->data || self->data->nativeImageMime != MIME_PNG) {
        gdk_content_formats_builder_add_mime_type(builder, MIME_PNG);
    }
    if (!self->data || self->data->nativeImageMime != MIME_SVG_XML) {
        gdk_content_formats_builder_add_mime_type(builder, MIME_SVG_XML);
    }
    if (!self->data || self->data->nativeImageMime != MIME_SVG) {
        gdk_content_formats_builder_add_mime_type(builder, MIME_SVG);
    }

    if (self->data && !self->data->text.empty()) {
        gdk_content_formats_builder_add_gtype(builder, G_TYPE_STRING);
        gdk_content_formats_builder_add_mime_type(builder, MIME_TEXT_UTF8);
        gdk_content_formats_builder_add_mime_type(builder, MIME_TEXT_PLAIN);
    }

    return gdk_content_formats_builder_free_to_formats(builder);
}

auto xoj_clipboard_content_provider_get_value(GdkContentProvider* provider, GValue* value, GError** error) -> gboolean {
    auto* self = reinterpret_cast<XojClipboardContentProvider*>(provider);
    if (!self->data) {
        return GDK_CONTENT_PROVIDER_CLASS(xoj_clipboard_content_provider_parent_class)
                ->get_value(provider, value, error);
    }

    if (G_VALUE_HOLDS(value, GDK_TYPE_TEXTURE)) {
        if (GdkTexture* tex = self->data->ensureTexture()) {
            g_value_set_object(value, tex);
            return TRUE;
        }
    } else if (G_VALUE_HOLDS(value, G_TYPE_STRING) && !self->data->text.empty()) {
        g_value_set_string(value, self->data->text.c_str());
        return TRUE;
    }

    return GDK_CONTENT_PROVIDER_CLASS(xoj_clipboard_content_provider_parent_class)->get_value(provider, value, error);
}

void onWriteMimeTypeFinished(GObject* source, GAsyncResult* res, gpointer userData) {
    GTask* task = G_TASK(userData);
    GError* error = nullptr;
    gsize bytesWritten = 0;

    if (g_output_stream_write_all_finish(G_OUTPUT_STREAM(source), res, &bytesWritten, &error)) {
        g_task_return_boolean(task, TRUE);
    } else {
        g_task_return_error(task, error);
    }
    g_object_unref(task);
}

void xoj_clipboard_content_provider_write_mime_type_async(GdkContentProvider* provider, const char* mimeType,
                                                          GOutputStream* stream, int ioPriority,
                                                          GCancellable* cancellable, GAsyncReadyCallback callback,
                                                          gpointer userData) {
    auto* self = reinterpret_cast<XojClipboardContentProvider*>(provider);
    GTask* task = g_task_new(provider, cancellable, callback, userData);

    GBytes* bytes = nullptr;
    if (self->data) {
        if (std::strcmp(mimeType, MIME_XOURNAL) == 0 && self->data->xournalBytes) {
            bytes = g_bytes_ref(self->data->xournalBytes);
        } else if (!self->data->nativeImageMime.empty() && self->data->nativeImageData &&
                   !self->data->nativeImageData->empty() &&
                   std::strcmp(mimeType, self->data->nativeImageMime.c_str()) == 0) {
            auto* holder = new std::shared_ptr<const std::string>(self->data->nativeImageData);
            bytes = g_bytes_new_with_free_func(
                    (*holder)->data(), (*holder)->size(),
                    +[](gpointer p) { delete static_cast<std::shared_ptr<const std::string>*>(p); }, holder);
        } else if (std::strcmp(mimeType, MIME_PNG) == 0) {
            if (GBytes* png = self->data->ensurePngBytes()) {
                bytes = g_bytes_ref(png);
            }
        } else if (std::strcmp(mimeType, MIME_SVG_XML) == 0 || std::strcmp(mimeType, MIME_SVG) == 0) {
            if (GBytes* svg = self->data->ensureSvgBytes()) {
                bytes = g_bytes_ref(svg);
            }
        } else if ((std::strcmp(mimeType, MIME_TEXT_UTF8) == 0 || std::strcmp(mimeType, MIME_TEXT_PLAIN) == 0) &&
                   !self->data->text.empty()) {
            bytes = g_bytes_new(self->data->text.data(), self->data->text.size());
        }
    }

    if (!bytes) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Unsupported clipboard MIME type: %s",
                                mimeType);
        g_object_unref(task);
        return;
    }

    gsize size = 0;
    const void* rawData = g_bytes_get_data(bytes, &size);
    g_task_set_task_data(task, bytes, reinterpret_cast<GDestroyNotify>(g_bytes_unref));

    g_output_stream_write_all_async(stream, rawData, size, ioPriority, cancellable, onWriteMimeTypeFinished, task);
}

auto xoj_clipboard_content_provider_write_mime_type_finish(GdkContentProvider* /*provider*/, GAsyncResult* result,
                                                           GError** error) -> gboolean {
    return g_task_propagate_boolean(G_TASK(result), error);
}

void xoj_clipboard_content_provider_finalize(GObject* object) {
    auto* self = reinterpret_cast<XojClipboardContentProvider*>(object);
    delete self->data;
    self->data = nullptr;
    G_OBJECT_CLASS(xoj_clipboard_content_provider_parent_class)->finalize(object);
}

void xoj_clipboard_content_provider_init(XojClipboardContentProvider* self) { self->data = nullptr; }

void xoj_clipboard_content_provider_class_init(XojClipboardContentProviderClass* klass) {
    GObjectClass* objectClass = G_OBJECT_CLASS(klass);
    objectClass->finalize = xoj_clipboard_content_provider_finalize;

    GdkContentProviderClass* providerClass = GDK_CONTENT_PROVIDER_CLASS(klass);
    providerClass->ref_formats = xoj_clipboard_content_provider_ref_formats;
    providerClass->get_value = xoj_clipboard_content_provider_get_value;
    providerClass->write_mime_type_async = xoj_clipboard_content_provider_write_mime_type_async;
    providerClass->write_mime_type_finish = xoj_clipboard_content_provider_write_mime_type_finish;
}

auto xoj_clipboard_content_provider_new(ClipboardProviderData* data) -> GdkContentProvider* {
    auto* self =
            static_cast<XojClipboardContentProvider*>(g_object_new(xoj_clipboard_content_provider_get_type(), nullptr));
    self->data = data;
    return GDK_CONTENT_PROVIDER(self);
}

/// Largest amount of data we accept to read from the clipboard / a pasted file into memory
constexpr gsize MAX_PASTE_BYTES = 256UL * 1024UL * 1024UL;
constexpr gsize PASTE_CHUNK_BYTES = 256UL * 1024UL;

struct ReadAllState {
    xoj::util::GObjectSPtr<GInputStream> stream;
    xoj::util::GObjectSPtr<GCancellable> cancellable;
    std::shared_ptr<bool> alive;
    GByteArray* data = g_byte_array_new();
    std::function<void(GBytes* bytes, bool cancelled)> callback;
    ~ReadAllState() { g_byte_array_free(data, true); }
};

void readAllNextChunk(ReadAllState* st);

void onReadAllChunk(GObject* source, GAsyncResult* res, gpointer userData) {
    auto* st = static_cast<ReadAllState*>(userData);
    GError* error = nullptr;
    GBytes* chunk = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), res, &error);

    if (!st->alive || !*st->alive) {
        if (chunk) {
            g_bytes_unref(chunk);
        }
        g_clear_error(&error);
        g_input_stream_close_async(st->stream.get(), G_PRIORITY_DEFAULT, nullptr, nullptr, nullptr);
        delete st;
        return;
    }

    bool cancelled = false;
    GBytes* result = nullptr;
    if (error) {
        cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        if (!cancelled) {
            g_warning("Failed to read pasted data: %s", error->message);
        }
        g_error_free(error);
    } else if (g_bytes_get_size(chunk) == 0) {
        result = g_byte_array_free_to_bytes(st->data);
        st->data = g_byte_array_new();
    } else {
        gsize len = 0;
        const void* d = g_bytes_get_data(chunk, &len);
        if (st->data->len + len > MAX_PASTE_BYTES) {
            g_warning("Pasted data is too big (more than %zu bytes): ignoring it", MAX_PASTE_BYTES);
        } else {
            g_byte_array_append(st->data, static_cast<const guint8*>(d), static_cast<guint>(len));
            g_bytes_unref(chunk);
            readAllNextChunk(st);
            return;
        }
    }
    if (chunk) {
        g_bytes_unref(chunk);
    }

    g_input_stream_close_async(st->stream.get(), G_PRIORITY_DEFAULT, nullptr, nullptr, nullptr);
    if (st->alive && *st->alive) {
        st->callback(result, cancelled);
    }
    if (result) {
        g_bytes_unref(result);
    }
    delete st;
}

void readAllNextChunk(ReadAllState* st) {
    g_input_stream_read_bytes_async(st->stream.get(), PASTE_CHUNK_BYTES, G_PRIORITY_DEFAULT, st->cancellable.get(),
                                    onReadAllChunk, st);
}

/// Reads the whole stream into memory asynchronously, refusing more than MAX_PASTE_BYTES. Takes ownership of stream.
void readAllCapped(GInputStream* stream, GCancellable* cancellable, std::shared_ptr<bool> alive,
                   std::function<void(GBytes* bytes, bool cancelled)> cb) {
    auto* st = new ReadAllState();
    st->stream.reset(stream, xoj::util::adopt);
    st->cancellable.reset(cancellable, xoj::util::ref);
    st->alive = std::move(alive);
    st->callback = std::move(cb);
    readAllNextChunk(st);
}

auto ElementCompareFunc(const Element* a, const Element* b) -> bool {
    const auto& pa = a->getOrigin();
    const auto& pb = b->getOrigin();
    return pa.y < pb.y || (pa.y == pb.y && pa.x < pb.x);
}

}  // namespace

struct ClipboardHandler::AsyncContext {
    ClipboardHandler* handler = nullptr;
    std::shared_ptr<bool> alive;
};

struct ClipboardHandler::UriPasteState {
    ClipboardHandler* handler = nullptr;
    std::shared_ptr<bool> alive;
    std::vector<xoj::util::GObjectSPtr<GFile>> files;
    size_t next = 0;
};

ClipboardListener::~ClipboardListener() = default;

ClipboardHandler::ClipboardHandler(ClipboardListener* listener, GtkWidget* widget):
        ClipboardHandler(listener, widget ? gtk_widget_get_clipboard(widget) : nullptr) {}

ClipboardHandler::ClipboardHandler(ClipboardListener* listener, GdkClipboard* clipboard):
        listener(listener),
        clipboard(clipboard),
        cancellable(g_cancellable_new(), xoj::util::adopt),
        alive(std::make_shared<bool>(true)) {
    if (this->clipboard) {
        this->handlerId = g_signal_connect(this->clipboard, "changed", G_CALLBACK(&changedCallback), this);
    }

    this->listener->clipboardCutCopyEnabled(false);
    this->updateFormats();
}

ClipboardHandler::~ClipboardHandler() {
    if (this->alive) {
        *this->alive = false;
    }
    if (this->cancellable) {
        g_cancellable_cancel(this->cancellable.get());
    }
    if (this->clipboard && this->handlerId != std::numeric_limits<gulong>::max()) {
        g_signal_handler_disconnect(this->clipboard, this->handlerId);
    }
}

auto ClipboardHandler::makeAsyncContext() const -> AsyncContext* {
    return new AsyncContext{const_cast<ClipboardHandler*>(this), this->alive};
}

auto ClipboardHandler::paste() -> bool {
    this->updateFormats();
    this->dispatchPaste();
    return true;
}

auto ClipboardHandler::cut() -> bool {
    bool result = this->copy();
    if (result) {
        // Never destroy the user's content if nothing made it to the clipboard
        this->listener->deleteSelection();
    }

    return result;
}

auto ClipboardHandler::copy() -> bool {
    if (!this->selection || !this->clipboard) {
        return false;
    }

    /////////////////////////////////////////////////////////////////
    // prepare xournal contents
    /////////////////////////////////////////////////////////////////

    ObjectOutputStream out(new BinObjectEncoding());
    out.writeString(PROJECT_STRING);
    this->selection->serialize(out);

    GString* rawXournal = out.stealData();
    const gsize xournalLen = rawXournal->len;
    gchar* xournalBuf = g_string_free(rawXournal, false);
    GBytes* xournalBytes = g_bytes_new_take(xournalBuf, xournalLen);

    /////////////////////////////////////////////////////////////////
    // prepare text contents
    /////////////////////////////////////////////////////////////////

    std::multiset<const Text*, decltype(&ElementCompareFunc)> textElements(ElementCompareFunc);

    for (const Element* e: this->selection->getElementsView()) {
        if (e->getType() == ELEMENT_TEXT) {
            textElements.insert(dynamic_cast<const Text*>(e));
        }
    }

    string text{};
    for (const Text* t: textElements) {
        if (!text.empty()) {
            text += "\n";
        }
        text += t->getText();
    }

    /////////////////////////////////////////////////////////////////
    // preserve native encoded media payload when copying a single Image
    /////////////////////////////////////////////////////////////////

    string nativeImageMime;
    std::shared_ptr<const std::string> nativeImageData;
    const auto& elements = this->selection->getElementsView();
    if (elements.size() == 1 && elements[0]->getType() == ELEMENT_IMAGE) {
        const auto* img = static_cast<const Image*>(elements[0]);
        if (img->hasData()) {
            const std::string_view mime = img->getMimeType();
            if (!mime.empty()) {
                nativeImageMime = std::string(mime);
                nativeImageData = img->getSharedData();
            }
        }
    }

    /////////////////////////////////////////////////////////////////
    // record vector snapshot for lazy PNG & SVG serialization
    /////////////////////////////////////////////////////////////////

    const double width = selection->getWidth();
    const double height = selection->getHeight();
    cairo_rectangle_t extents{0.0, 0.0, width, height};
    cairo_surface_t* recordingSurface = cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, &extents);
    cairo_t* cr = cairo_create(recordingSurface);
    cairo_translate(cr, -selection->getOriginalXOnView(), -selection->getOriginalYOnView());

    xoj::view::ElementContainerView view(this->selection);
    view.draw(xoj::view::Context::createDefault(cr));
    cairo_destroy(cr);

    /////////////////////////////////////////////////////////////////
    // publish lazy GdkContentProvider to GdkClipboard
    /////////////////////////////////////////////////////////////////

    auto* providerData = new ClipboardProviderData(xournalBytes, std::move(text), recordingSurface, width, height,
                                                   std::move(nativeImageMime), std::move(nativeImageData));
    GdkContentProvider* provider = xoj_clipboard_content_provider_new(providerData);
    gdk_clipboard_set_content(this->clipboard, provider);
    g_object_unref(provider);

    return true;
}

void ClipboardHandler::setSelection(EditSelection* selection) {
    this->selection = selection;

    this->listener->clipboardCutCopyEnabled(selection != nullptr);
}

void ClipboardHandler::setCopyCutEnabled(bool enabled) {
    if (enabled) {
        listener->clipboardCutCopyEnabled(true);
    } else if (!selection) {
        listener->clipboardCutCopyEnabled(false);
    }
}

void ClipboardHandler::changedCallback(GdkClipboard* /*clip*/, ClipboardHandler* handler) { handler->updateFormats(); }

void ClipboardHandler::updateFormats() {
    if (!this->clipboard) {
        this->containsXournal = false;
        this->containsUri = false;
        this->containsImage = false;
        this->containsText = false;
        this->availableEncodedMimes.clear();
        this->listener->clipboardPasteEnabled(false);
        return;
    }

    GdkContentFormats* formats = gdk_clipboard_get_formats(this->clipboard);
    GdkContentFormats* expanded = gdk_content_formats_union_deserialize_gtypes(gdk_content_formats_ref(formats));
    // For local providers (e.g. GdkTexture-only), inspect the provider's native formats so GDK's
    // synthesized texture serializers (e.g. image/webp) don't shadow direct GdkTexture -> PNG handling.
    GdkContentFormats* nativeFormats = nullptr;
    if (GdkContentProvider* localProvider = gdk_clipboard_get_content(this->clipboard)) {
        nativeFormats = gdk_content_provider_ref_formats(localProvider);
    } else {
        nativeFormats = gdk_content_formats_ref(formats);
    }

    this->containsXournal = gdk_content_formats_contain_mime_type(formats, MIME_XOURNAL);

    this->availableEncodedMimes.clear();
    for (const char* mime: xoj::media::supportedClipboardImageMimes()) {
        if (gdk_content_formats_contain_mime_type(nativeFormats, mime)) {
            this->availableEncodedMimes.push_back(mime);
        }
    }

    this->containsUri = gdk_content_formats_contain_gtype(expanded, GDK_TYPE_FILE_LIST);
    this->containsImage = gdk_content_formats_contain_gtype(expanded, GDK_TYPE_TEXTURE);
    this->containsText = gdk_content_formats_contain_gtype(expanded, G_TYPE_STRING);

    gdk_content_formats_unref(nativeFormats);
    gdk_content_formats_unref(expanded);

    this->listener->clipboardPasteEnabled(this->containsText || this->containsXournal ||
                                          !this->availableEncodedMimes.empty() || this->containsUri ||
                                          this->containsImage);
}

void ClipboardHandler::requestUris() {
    gdk_clipboard_read_value_async(this->clipboard, GDK_TYPE_FILE_LIST, G_PRIORITY_DEFAULT, this->cancellable.get(),
                                   pasteClipboardUris, makeAsyncContext());
}

void ClipboardHandler::requestImage() {
    gdk_clipboard_read_texture_async(this->clipboard, this->cancellable.get(), pasteClipboardTexture, makeAsyncContext());
}

void ClipboardHandler::requestText() {
    gdk_clipboard_read_text_async(this->clipboard, this->cancellable.get(), pasteClipboardText, makeAsyncContext());
}

void ClipboardHandler::failXournalPaste() {
    g_warning("Failed to read the Xournal++ clipboard contents, trying other formats");
    if (!this->dispatchPaste(true)) {
        XojMsgBox::showErrorToUser(nullptr, _("Could not paste: the clipboard content is invalid or too big."));
    }
}

void ClipboardHandler::fallbackAfterEncodedImageFailure() {
    if (this->containsUri) {
        this->requestUris();
    } else if (this->containsImage) {
        this->requestImage();
    } else if (this->containsText) {
        this->requestText();
    }
}

void ClipboardHandler::fallbackAfterUriFailure() {
    if (this->containsImage) {
        this->requestImage();
    } else if (this->containsText) {
        this->requestText();
    }
}

void ClipboardHandler::pasteClipboardContents(GObject* source, GAsyncResult* res, gpointer userData) {
    std::unique_ptr<AsyncContext> ctx(static_cast<AsyncContext*>(userData));
    GError* error = nullptr;
    const char* outMime = nullptr;
    GInputStream* stream = gdk_clipboard_read_finish(GDK_CLIPBOARD(source), res, &outMime, &error);
    if (!ctx || !ctx->alive || !*ctx->alive) {
        if (stream) {
            g_object_unref(stream);
        }
        g_clear_error(&error);
        return;
    }

    ClipboardHandler* handler = ctx->handler;
    if (error) {
        const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        if (!cancelled) {
            g_warning("Failed to read Xournal clipboard contents: %s", error->message);
        }
        g_error_free(error);
        if (stream) {
            g_object_unref(stream);
        }
        if (!cancelled) {
            handler->failXournalPaste();
        }
        return;
    }
    if (!stream) {
        handler->failXournalPaste();
        return;
    }

    readAllCapped(stream, handler->cancellable.get(), handler->alive,
                  [handler](GBytes* bytes, bool cancelled) {
                      if (!cancelled) {
                          handler->onXournalBytes(bytes);
                      }
                  });
}

void ClipboardHandler::onXournalBytes(GBytes* bytes) {
    gsize length = 0;
    const void* data = bytes ? g_bytes_get_data(bytes, &length) : nullptr;

    ObjectInputStream in;
    if (data && length > 0 && in.read(static_cast<const char*>(data), length)) {
        this->listener->clipboardPasteXournal(in);
        return;
    }
    this->failXournalPaste();
}

void ClipboardHandler::pasteClipboardEncodedImage(GObject* source, GAsyncResult* res, gpointer userData) {
    std::unique_ptr<AsyncContext> ctx(static_cast<AsyncContext*>(userData));
    GError* error = nullptr;
    const char* outMime = nullptr;
    GInputStream* stream = gdk_clipboard_read_finish(GDK_CLIPBOARD(source), res, &outMime, &error);
    if (!ctx || !ctx->alive || !*ctx->alive) {
        if (stream) {
            g_object_unref(stream);
        }
        g_clear_error(&error);
        return;
    }

    ClipboardHandler* handler = ctx->handler;
    if (error) {
        const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        g_error_free(error);
        if (stream) {
            g_object_unref(stream);
        }
        if (!cancelled) {
            handler->fallbackAfterEncodedImageFailure();
        }
        return;
    }

    if (!stream) {
        handler->fallbackAfterEncodedImageFailure();
        return;
    }

    readAllCapped(stream, handler->cancellable.get(), handler->alive,
                  [handler](GBytes* bytes, bool cancelled) {
                      if (cancelled) {
                          return;
                      }
                      gsize length = 0;
                      const void* d = bytes ? g_bytes_get_data(bytes, &length) : nullptr;
                      const std::string_view view(d ? static_cast<const char*>(d) : "", d ? length : 0);
                      if (!view.empty() && xoj::media::probeEncodedImage(view).isKnown()) {
                          handler->listener->clipboardPasteImageData(std::string(view));
                          return;
                      }
                      handler->fallbackAfterEncodedImageFailure();
                  });
}

void ClipboardHandler::pasteNextMediaFile(std::shared_ptr<UriPasteState> st) {
    if (!st || !st->alive || !*st->alive) {
        return;
    }
    if (st->next >= st->files.size()) {
        st->handler->fallbackAfterUriFailure();
        return;
    }

    GFile* file = st->files[st->next++].get();
    auto* stateHolder = new std::shared_ptr<UriPasteState>(st);
    g_file_read_async(
            file, G_PRIORITY_DEFAULT, st->handler->cancellable.get(),
            +[](GObject* source, GAsyncResult* res, gpointer data) {
                std::unique_ptr<std::shared_ptr<UriPasteState>> holder(
                        static_cast<std::shared_ptr<UriPasteState>*>(data));
                auto st = std::move(*holder);
                GError* error = nullptr;
                GFileInputStream* stream = g_file_read_finish(G_FILE(source), res, &error);
                if (!st || !st->alive || !*st->alive) {
                    if (stream) {
                        g_object_unref(stream);
                    }
                    g_clear_error(&error);
                    return;
                }
                if (error) {
                    const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
                    g_error_free(error);
                    if (stream) {
                        g_object_unref(stream);
                    }
                    if (!cancelled) {
                        pasteNextMediaFile(std::move(st));
                    }
                    return;
                }
                if (!stream) {
                    pasteNextMediaFile(std::move(st));
                    return;
                }

                readAllCapped(
                        G_INPUT_STREAM(stream), st->handler->cancellable.get(), st->alive,
                        [st](GBytes* bytes, bool cancelled) {
                            if (cancelled) {
                                return;
                            }
                            gsize length = 0;
                            const void* d = bytes ? g_bytes_get_data(bytes, &length) : nullptr;
                            const std::string_view view(d ? static_cast<const char*>(d) : "", d ? length : 0);
                            if (!view.empty() && xoj::media::probeEncodedImage(view).isKnown()) {
                                st->handler->listener->clipboardPasteImageData(std::string(view));
                                return;
                            }
                            pasteNextMediaFile(st);
                        });
            },
            stateHolder);
}

void ClipboardHandler::pasteClipboardUris(GObject* source, GAsyncResult* res, gpointer userData) {
    std::unique_ptr<AsyncContext> ctx(static_cast<AsyncContext*>(userData));
    GError* error = nullptr;
    const GValue* val = gdk_clipboard_read_value_finish(GDK_CLIPBOARD(source), res, &error);
    if (!ctx || !ctx->alive || !*ctx->alive) {
        g_clear_error(&error);
        return;
    }

    ClipboardHandler* handler = ctx->handler;
    if (error) {
        const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        g_error_free(error);
        if (!cancelled) {
            handler->fallbackAfterUriFailure();
        }
        return;
    }

    if (val && G_VALUE_HOLDS(val, GDK_TYPE_FILE_LIST)) {
        auto* fileList = static_cast<GdkFileList*>(g_value_get_boxed(val));
        GSList* files = fileList ? gdk_file_list_get_files(fileList) : nullptr;
        auto st = std::make_shared<UriPasteState>(UriPasteState{handler, handler->alive, {}, 0});
        for (GSList* l = files; l != nullptr; l = l->next) {
            GFile* file = G_FILE(l->data);
            if (!file || !g_file_is_native(file)) {
                continue;
            }

            gchar* basename = g_file_get_basename(file);
            const bool isImageFile = basename && xoj::media::isSupportedImageExtension(basename);
            g_free(basename);
            if (isImageFile) {
                st->files.emplace_back(file, xoj::util::ref);
            }
        }
        g_slist_free(files);
        // Loads the files asynchronously without blocking the UI thread; falls back on texture/text if none is valid
        pasteNextMediaFile(std::move(st));
        return;
    }

    handler->fallbackAfterUriFailure();
}

void ClipboardHandler::pasteClipboardTexture(GObject* source, GAsyncResult* res, gpointer userData) {
    std::unique_ptr<AsyncContext> ctx(static_cast<AsyncContext*>(userData));
    GError* error = nullptr;
    GdkTexture* texture = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(source), res, &error);
    if (!ctx || !ctx->alive || !*ctx->alive) {
        if (texture) {
            g_object_unref(texture);
        }
        g_clear_error(&error);
        return;
    }

    if (error) {
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_warning("Trying to paste image, but failed to read texture: %s", error->message);
        }
        g_error_free(error);
        if (texture) {
            g_object_unref(texture);
        }
        return;
    }

    if (!texture) {
        g_warning("Trying to paste image, but texture is null");
        return;
    }

    GBytes* pngBytes = gdk_texture_save_to_png_bytes(texture);
    g_object_unref(texture);
    if (!pngBytes) {
        g_warning("Trying to paste image, but PNG conversion failed");
        return;
    }

    gsize length = 0;
    const void* data = g_bytes_get_data(pngBytes, &length);
    if (data && length > 0) {
        ctx->handler->listener->clipboardPasteImageData(std::string(static_cast<const char*>(data), length));
    } else {
        g_warning("Trying to paste image, but PNG conversion produced empty bytes");
    }
    g_bytes_unref(pngBytes);
}

void ClipboardHandler::pasteClipboardText(GObject* source, GAsyncResult* res, gpointer userData) {
    std::unique_ptr<AsyncContext> ctx(static_cast<AsyncContext*>(userData));
    GError* error = nullptr;
    char* text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), res, &error);
    if (!ctx || !ctx->alive || !*ctx->alive) {
        g_free(text);
        g_clear_error(&error);
        return;
    }

    if (error) {
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_warning("Failed to read clipboard text: %s", error->message);
        }
        g_error_free(error);
        g_free(text);
        return;
    }

    if (text) {
        ctx->handler->listener->clipboardPasteText(text);
        g_free(text);
    }
}

bool ClipboardHandler::dispatchPaste(bool skipXournal) {
    if (!this->clipboard) {
        return false;
    }
    if (!skipXournal && this->containsXournal) {
        const char* mimes[] = {MIME_XOURNAL, nullptr};
        gdk_clipboard_read_async(this->clipboard, mimes, G_PRIORITY_DEFAULT, this->cancellable.get(),
                                 pasteClipboardContents, makeAsyncContext());
    } else if (!this->availableEncodedMimes.empty()) {
        std::vector<const char*> mimes = this->availableEncodedMimes;
        mimes.push_back(nullptr);
        gdk_clipboard_read_async(this->clipboard, mimes.data(), G_PRIORITY_DEFAULT, this->cancellable.get(),
                                 pasteClipboardEncodedImage, makeAsyncContext());
    } else if (this->containsUri) {
        this->requestUris();
    } else if (this->containsImage) {
        this->requestImage();
    } else if (this->containsText) {
        this->requestText();
    } else {
        return false;
    }
    return true;
}
