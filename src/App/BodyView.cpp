#include <App/BodyView.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/Web/AKWebPlatform.h>
#include <CZ/AK/Web/AKWebView.h>
#include <CZ/Core/Events/CZColorSchemeEvent.h>
#include <CZ/Core/Events/CZPointerScrollEvent.h>
#include <CZ/Core/Events/CZTouchCancelEvent.h>
#include <CZ/Core/Events/CZTouchDownEvent.h>
#include <CZ/Core/Events/CZTouchMoveEvent.h>
#include <CZ/Core/Events/CZTouchUpEvent.h>
#include <linux/input-event-codes.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

using namespace CZ;
using AKWebPlatform::Callback;

namespace ML
{

/// Of Mail's own script: the page doesn't see it, and it isn't subject to its rules.
static constexpr const char *World { "mail" };

static constexpr float MinZoom { 0.5f };

/// Tells what happens in the page. The page's own scripts aren't run.
static constexpr const char *Script { R"JS(
(() => {
    const post = m => webkit.messageHandlers.mail.postMessage(m);
    let width = 0, height = 0, viewport = 0, top = 0, wait = 0;

    const measure = () => {
        const html = document.documentElement, body = document.body;
        if (!body) return;
        const w = html.scrollWidth, v = innerWidth;
        const h = Math.max(html.getBoundingClientRect().height, body.offsetTop + body.scrollHeight);
        if (w === width && h === height && v === viewport) return;
        width = w; height = h; viewport = v;
        post({ width, height, viewport });
    };

    const selected = () => { clearTimeout(wait); wait = 0; return String(getSelection()); };
    const linkOf = e => e.target.closest?.('a[href],area[href]');

    document.addEventListener('DOMContentLoaded', () => {
        const observer = new ResizeObserver(measure);
        observer.observe(document.documentElement);
        observer.observe(document.body);
        measure();
    });
    addEventListener('load', measure);
    addEventListener('resize', measure);

    // Only Mail scrolls it
    globalThis.scrollPage = y => { top = y; scrollTo(0, y); };
    addEventListener('scroll', () => { if (Math.abs(scrollY - top) > 1) scrollTo(0, top); });

    document.addEventListener('selectionchange', () => { wait ||= setTimeout(() => post({ selection: selected() }), 30); });
    document.addEventListener('dragstart', e => e.preventDefault(), true);
    document.addEventListener('securitypolicyviolation', e => {
        if (e.effectiveDirective === 'img-src' && /^(https?:|\/\/)/i.test(e.blockedURI)) post({ blocked: true });
    });

    document.addEventListener('click', e => {
        const href = linkOf(e)?.getAttribute('href').trim();
        if (!href?.startsWith('#')) return;
        e.preventDefault();
        let id = href.slice(1);
        try { id = decodeURIComponent(id); } catch {}
        const to = id && (document.getElementById(id) ?? document.getElementsByName(id)[0]);
        if (to) post({ anchor: to.getBoundingClientRect().top + scrollY });
    }, true);

    document.addEventListener('contextmenu', e => {
        e.preventDefault();
        const link = linkOf(e), selection = getSelection();
        if (selection.isCollapsed && !link) {
            // The word under the pointer
            const at = document.caretRangeFromPoint(e.clientX, e.clientY);
            const node = at?.startContainer;
            if (node?.nodeType === Node.TEXT_NODE) {
                const around = document.createRange();
                around.selectNodeContents(node);
                const over = [...around.getClientRects()].some(r => e.clientX >= r.left - 3 && e.clientX <= r.right + 3 && e.clientY >= r.top && e.clientY <= r.bottom);
                const part = /[\p{L}\p{N}_']/u, text = node.data;
                let from = at.startOffset, to = from;
                while (from > 0 && part.test(text[from - 1])) from--;
                while (to < text.length && part.test(text[to])) to++;
                if (over && to > from) selection.setBaseAndExtent(node, from, node, to);
            }
        }
        post({ menu: link?.href ?? '', selection: selected() });
    });
})();
)JS" };

/* -------------------------------------------- Page -------------------------------------------- */

class BodyView::Page final : public AKWebView
{
public:
    Page(BodyView &body, AKWebView *related) noexcept : AKWebView(&body, related), m_body(body)
    {
        layout().setPositionType(YGPositionTypeAbsolute);
        setKeyboardFocusable(false); // The window has the shortcuts

        if (!webView())
            return;

        WebKitSettings *settings { webkit_web_view_get_settings(webView()) };
        webkit_settings_set_enable_javascript_markup(settings, FALSE); // Only Mail's
        webkit_settings_set_enable_media(settings, FALSE);
        webkit_settings_set_enable_webgl(settings, FALSE);
        webkit_settings_set_enable_webaudio(settings, FALSE);
        webkit_settings_set_enable_webrtc(settings, FALSE);
        webkit_settings_set_enable_page_cache(settings, FALSE);
        webkit_settings_set_enable_fullscreen(settings, FALSE);
        webkit_settings_set_default_font_family(settings, "Inter");
        webkit_settings_set_default_font_size(settings, 13);
        webkit_settings_set_default_monospace_font_size(settings, 12);

        m_manager = WEBKIT_USER_CONTENT_MANAGER(g_object_ref(webkit_web_view_get_user_content_manager(webView())));
        WebKitUserScript *script { webkit_user_script_new_for_world(Script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, World, nullptr, nullptr) };
        webkit_user_content_manager_add_script(m_manager, script);
        webkit_user_script_unref(script);
        g_signal_connect(m_manager, "script-message-received::mail", Callback(+[](WebKitUserContentManager*, JSCValue *value, Page *self){ self->message(value); }), this);
        webkit_user_content_manager_register_script_message_handler(m_manager, "mail", World);

        g_signal_connect(webView(), "decide-policy", Callback(+[](WebKitWebView*, WebKitPolicyDecision *decision, WebKitPolicyDecisionType type, Page *self) -> gboolean {
            return self->decide(decision, type);
        }), this);
        g_signal_connect(webView(), "web-process-terminated", Callback(+[](WebKitWebView*, WebKitWebProcessTerminationReason, Page *self){ self->m_body.crashed(); }), this);
        g_object_set_data(G_OBJECT(webView()), "mail-page", this);
    }

    ~Page() noexcept
    {
        if (!webView())
            return;

        g_object_set_data(G_OBJECT(webView()), "mail-page", nullptr);
        g_signal_handlers_disconnect_by_data(webView(), this);
        g_signal_handlers_disconnect_by_data(m_manager, this);
        g_object_unref(m_manager);
    }

    void show(const std::string &html) noexcept
    {
        if (!webView())
            return;

        setZoom(1.f);
        m_scroll = 0.f;
        GBytes *bytes { g_bytes_new(html.data(), html.size()) };
        webkit_web_view_load_bytes(webView(), bytes, "text/html", "UTF-8", nullptr);
        g_bytes_unref(bytes);
    }

    void run(const char *script) noexcept
    {
        if (webView())
            webkit_web_view_evaluate_javascript(webView(), script, -1, World, nullptr, nullptr, nullptr, nullptr);
    }

    void scrollTo(float y) noexcept
    {
        if (std::abs(y - m_scroll) < 0.5f)
            return;

        m_scroll = y;
        char script[64], number[G_ASCII_DTOSTR_BUF_SIZE];
        snprintf(script, sizeof(script), "scrollPage(%s)", g_ascii_formatd(number, sizeof(number), "%.2f", double(y / m_zoom)));
        run(script);
    }

    float zoom() const noexcept { return m_zoom; }

    void setZoom(float zoom) noexcept
    {
        if (m_zoom == zoom)
            return;

        m_zoom = zoom;
        webkit_web_view_set_zoom_level(webView(), double(zoom));
    }

    std::shared_ptr<const Mail> mail() const noexcept { return m_body.m_mail; }

protected:
    void pointerButtonEvent(const CZPointerButtonEvent &e) override
    {
        // Not a mouse's back and forward: there's nowhere to go
        if (e.button != BTN_LEFT && e.button != BTN_RIGHT && e.button != BTN_MIDDLE)
            return AKRenderable::pointerButtonEvent(e);

        if (e.pressed)
        {
            if (m_body.onPressed)
                m_body.onPressed();

            if (e.button == BTN_RIGHT)
                m_menuPress = e;
        }

        AKWebView::pointerButtonEvent(e);
    }

    /* What it's in is scrolled, and a finger's tap comes as the pointer's */

    void pointerScrollEvent(const CZPointerScrollEvent &e) override { AKRenderable::pointerScrollEvent(e); }

    /* It's as large as the message, and only Mail scrolls it: zoomed by pinching, part of it couldn't be seen */

    bool event(const CZEvent &e) noexcept override
    {
        return e.type() == CZEvent::Type::PointerPinchUpdate ? AKRenderable::event(e) : AKWebView::event(e);
    }
    void touchDownEvent(const CZTouchDownEvent &e) override { AKRenderable::touchDownEvent(e); }
    void touchMoveEvent(const CZTouchMoveEvent &e) override { AKRenderable::touchMoveEvent(e); }
    void touchUpEvent(const CZTouchUpEvent &e) override { AKRenderable::touchUpEvent(e); }
    void touchCancelEvent(const CZTouchCancelEvent &e) override { AKRenderable::touchCancelEvent(e); }

private:
    static std::optional<double> Number(JSCValue *of, const char *name) noexcept
    {
        std::optional<double> out;
        JSCValue *value { jsc_value_object_get_property(of, name) };

        if (value && jsc_value_is_number(value))
            out = jsc_value_to_double(value);

        g_clear_object(&value);
        return out;
    }

    static std::optional<std::string> Text(JSCValue *of, const char *name) noexcept
    {
        std::optional<std::string> out;
        JSCValue *value { jsc_value_object_get_property(of, name) };

        if (value && jsc_value_is_string(value))
        {
            char *text { jsc_value_to_string(value) };
            out = text ? text : "";
            g_free(text);
        }

        g_clear_object(&value);
        return out;
    }

    void message(JSCValue *m) noexcept
    {
        if (!jsc_value_is_object(m))
            return;

        if (const auto selection { Text(m, "selection") })
            m_body.m_selection = *selection;

        if (const auto width { Number(m, "width") }, height { Number(m, "height") }, viewport { Number(m, "viewport") }; width && height && viewport)
            m_body.measured(float(*width), float(*height), float(*viewport));
        else if (const auto link { Text(m, "menu") })
        {
            if (m_body.onContextMenu && m_menuPress)
                m_body.onContextMenu(*link, *m_menuPress);

            m_menuPress.reset();
        }
        else if (const auto y { Number(m, "anchor") }; y && m_body.onAnchor)
            m_body.onAnchor(float(*y) * m_zoom + m_body.padding());
        else if (jsc_value_object_has_property(m, "blocked") && !m_body.m_blocked)
        {
            m_body.m_blocked = true;

            if (m_body.onBlocked)
                m_body.onBlocked();
        }
    }

    /// Only the message itself: its links are opened elsewhere.
    bool decide(WebKitPolicyDecision *decision, WebKitPolicyDecisionType type) noexcept
    {
        if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION)
            return false;

        WebKitNavigationAction *action { webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(decision)) };
        const char *address { webkit_uri_request_get_uri(webkit_navigation_action_get_request(action)) };
        const std::string uri { address ? address : "" };
        const bool link { webkit_navigation_action_get_navigation_type(action) == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED };

        if (!link && type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && uri == "about:blank")
            return false;

        webkit_policy_decision_ignore(decision);

        if (link && webkit_navigation_action_is_user_gesture(action) && !uri.starts_with("about:") && m_body.onLink)
            m_body.onLink(uri);

        return true;
    }

    BodyView &m_body;
    WebKitUserContentManager *m_manager { nullptr };
    std::optional<CZPointerButtonEvent> m_menuPress; // Its menu comes a bit later
    float m_zoom { 1.f }, m_scroll { 0.f };
};

/* ------------------------------------------- Shared ------------------------------------------- */

/// Never shown: all the messages are drawn by its process, which stays ready for the next one.
static std::unique_ptr<AKWebView> s_first;
static WebKitNetworkSession *s_session { nullptr };

/// The pictures that come in the message ("cid:" and the id of an attachment).
static void AttachedPicture(WebKitURISchemeRequest *request, gpointer) noexcept
{
    WebKitWebView *web { webkit_uri_scheme_request_get_web_view(request) };
    auto *data { web ? g_object_get_data(G_OBJECT(web), "mail-page") : nullptr };
    const char *uri { webkit_uri_scheme_request_get_uri(request) };
    const auto mail { data ? BodyView::MailOf(data) : nullptr };

    if (mail && uri && std::string_view(uri).size() > 4)
    {
        const std::string id { DecodeFile(std::string_view(uri).substr(4)) };

        for (const Attachment &a : mail->attachments)
            if (a.id == id)
            {
                // The message lives as long as it's read
                GBytes *bytes { g_bytes_new_with_free_func(a.data.data(), a.data.size(),
                    [](gpointer held){ delete static_cast<std::shared_ptr<const Mail>*>(held); }, new std::shared_ptr<const Mail>(mail)) };
                GInputStream *stream { g_memory_input_stream_new_from_bytes(bytes) };
                webkit_uri_scheme_request_finish(request, stream, gint64(a.data.size()), a.type.starts_with("image/") ? a.type.c_str() : "image/png");
                g_object_unref(stream);
                g_bytes_unref(bytes);
                return;
            }
    }

    GError *error { g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "It isn't in the message") };
    webkit_uri_scheme_request_finish_error(request, error);
    g_error_free(error);
}

static AKWebView *First() noexcept
{
    if (!s_session)
    {
        // Nothing is kept, and no one is recognized
        s_session = webkit_network_session_new_ephemeral();
        webkit_cookie_manager_set_accept_policy(webkit_network_session_get_cookie_manager(s_session), WEBKIT_COOKIE_POLICY_ACCEPT_NEVER);
        AKWebView::SetSession(s_session);
        webkit_web_context_register_uri_scheme(webkit_web_context_get_default(), "cid", AttachedPicture, nullptr, nullptr);
    }

    if (!s_first)
    {
        s_first = std::make_unique<AKWebView>();
        s_first->setShown(false);
    }

    return s_first.get();
}

void BodyView::Unload() noexcept
{
    s_first.reset();
    AKWebView::SetSession(nullptr);
    g_clear_object(&s_session);
}

std::shared_ptr<const Mail> BodyView::MailOf(void *page) noexcept
{
    return static_cast<Page*>(page)->mail();
}

/* ------------------------------------------ BodyView ------------------------------------------ */

static std::string Css(SkColor c) noexcept
{
    char text[16];
    snprintf(text, sizeof(text), "#%02x%02x%02x%02x", SkColorGetR(c), SkColorGetG(c), SkColorGetB(c), SkColorGetA(c));
    return text;
}

BodyView::BodyView(AKNode *parent) noexcept : AKContainer(YGFlexDirectionColumn, false, parent)
{
    layout().setFlexShrink(0.f);
    m_back.layout().setPositionType(YGPositionTypeAbsolute);
    m_back.layout().setPosition(YGEdgeAll, 0.f);
    m_back.setVisible(false);
    m_patience.setCallback([this](CZTimer*){ setReady(); });
    m_again.setCallback([this](CZTimer*){
        m_page.reset();
        load();
    });
}

BodyView::~BodyView() noexcept = default;

void BodyView::setMail(std::shared_ptr<const Mail> mail, bool remote) noexcept
{
    m_mail = std::move(mail);
    m_remote = remote;
    m_crashes = 0;
    load();
}

void BodyView::load() noexcept
{
    m_selection.clear();
    m_blocked = false;
    m_again.stop();

    if (!m_mail)
    {
        m_page.reset();
        m_patience.stop();
        m_back.setVisible(false);
        m_ready = false;
        m_height = 0.f;
        layout().setHeight(0.f);
        return;
    }

    // One that chose its colors is shown as it was made, over white, unless it says that it also knows about the dark
    const bool dark { colorScheme() == CZColorScheme::Dark };
    m_paper = dark && m_mail->rich && HasColors(m_mail->html) && !KnowsDark(m_mail->html);
    const bool night { dark && !m_paper };
    const auto color { [this](const CZAdaptiveColor &c){ return Css(c.resolve(m_paper ? CZColorScheme::Light : colorScheme())); } };
    const std::string quote { night ? "#7d7aff" : "#5856d6" }, deeper { night ? "#30d158" : "#248a3d" };

    const std::string html {
        // The rules it's made for: old ones, except for what a page without a type gets
        "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Transitional//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-transitional.dtd\">"
        "<meta charset=\"utf-8\"><meta name=\"referrer\" content=\"no-referrer\">"
        "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src cid: data:" + std::string(m_remote ? " https: http:" : "") +
        "; style-src 'unsafe-inline'" + (m_remote ? " https: http:; font-src https: http: data:" : "; font-src data:") + "\">"
        "<style>"
        ":root{color-scheme:" + (night ? "dark" : "light") + "}"
        "html{overflow:hidden!important;height:auto!important;min-height:0!important;color:" + color(AKTheme::Label) + "}"
        "body{margin:0;height:auto!important;min-height:0!important;font:13px/1.35 Inter,sans-serif;overflow-wrap:break-word}"
        "body>p:first-child,body>div:first-child>p:first-child{margin-top:0}"
        "a:link{color:" + color(AKTheme::Link) + "}"
        "hr{border:0;border-top:1px solid " + color(AKTheme::SecondaryLabel) + "}"
        "::selection{background:" + color(AKTheme::SelectedTextBackground) + "}"
        "img[src^=\"cid:\"]{max-width:100%;object-fit:contain}img[src^=\"cid:\"][width]{height:auto}td img[src^=\"cid:\"]{max-width:none}" // Photos, not the ones of layouts
        "blockquote[type=cite],blockquote.gmail_quote{margin:0 0 0 2px;padding:0 0 0 10px;border-left:2px solid " + quote + ";color:" + quote + "}"
        "blockquote[type=cite] blockquote[type=cite]{border-left-color:" + deeper + ";color:" + deeper + "}"
        "</style>" + TameStyles(TameHtml(m_mail->html), night) };

    if (!m_page)
    {
        // Until its height is known, it's laid out but not seen
        m_page = std::make_unique<Page>(*this, First());
        m_page->setOpacity(0.f);
        m_page->layout().setHeight(600.f);
        m_ready = false;
    }

    m_back.setVisible(m_paper && m_ready);
    m_page->setBackgroundColor(m_paper ? SK_ColorWHITE : SK_ColorTRANSPARENT);
    m_page->layout().setPosition(YGEdgeLeft, padding());
    m_page->layout().setWidth(std::max(20.f, m_width - 2.f * padding()));
    m_page->show(html);

    if (!m_ready)
        m_patience.start(5000);
}

void BodyView::setReady() noexcept
{
    if (m_ready || !m_page)
        return;

    m_patience.stop();
    m_ready = true;
    m_page->setOpacity(1.f);
    m_back.setVisible(m_paper);
    place();

    if (onResized)
        onResized();
}

void BodyView::measured(float width, float height, float viewport) noexcept
{
    if (!m_page)
        return;

    // Made for a wider window: smaller, so all of it is seen. It's measured again then
    if (width > viewport + 1.f && m_page->zoom() > MinZoom)
    {
        const float zoom { std::clamp((m_width - 2.f * padding()) / width, MinZoom, 1.f) };

        if (zoom < m_page->zoom() - 0.001f)
        {
            m_page->setZoom(zoom);
            return;
        }
    }

    const float total { std::ceil(height * m_page->zoom()) + 2.f * padding() };
    const bool resized { total != m_height };
    m_height = total;
    layout().setHeight(m_height);
    place();

    if (!m_ready)
        setReady();
    else if (resized && onResized)
        onResized();
}

void BodyView::setWidth(float width) noexcept
{
    if (std::abs(width - m_width) < 0.5f)
        return;

    const float was { m_width - 2.f * padding() }, now { std::max(20.f, width - 2.f * padding()) };
    m_width = width;
    layout().setWidth(width);

    if (!m_page)
        return;

    m_page->layout().setWidth(now);

    // As wide as it was for the page, up to its real size
    if (was > 0.f && m_page->zoom() < 1.f)
        m_page->setZoom(std::clamp(m_page->zoom() * now / was, MinZoom, 1.f));
}

void BodyView::showRange(float top, float bottom) noexcept
{
    m_top = top;
    m_bottom = bottom;
    place();
}

void BodyView::place() noexcept
{
    if (!m_page || !m_ready)
        return;

    const float total { std::max(1.f, m_height - 2.f * padding()) }, limit { float(MaxPixels / std::max(scale(), 1)) };
    float height { total }, top { 0.f };

    // Too long: only what's in view, scrolled along with it
    if (total > limit)
    {
        height = std::clamp(std::ceil(m_bottom - m_top), 200.f, limit);
        top = std::round(std::clamp(m_top - padding(), 0.f, total - height));
    }

    m_page->layout().setPosition(YGEdgeTop, padding() + top);
    m_page->layout().setHeight(height);
    m_page->scrollTo(top);

    // Out of view it isn't drawn
    m_page->setShown(m_bottom <= m_top || (m_bottom > -200.f && m_top < m_height + 200.f));
}

void BodyView::selectAll() noexcept
{
    if (m_page)
        m_page->run("getSelection().selectAllChildren(document.body)");
}

void BodyView::clearSelection() noexcept
{
    if (!hasSelection())
        return;

    m_selection.clear();
    m_page->run("getSelection().removeAllRanges()");
}

void BodyView::crashed() noexcept
{
    // The process of all of them: a new one, unless it's this message what makes it fail
    s_first.reset();

    if (++m_crashes < 3)
        m_again.start(100);
    else
        m_patience.start(0);
}

void BodyView::colorSchemeEvent(const CZColorSchemeEvent &e)
{
    AKContainer::colorSchemeEvent(e);

    if (m_mail)
        load();
}

}
