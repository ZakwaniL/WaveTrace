#include "web_host.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QJsonDocument>
#include <QLibrary>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <atomic>
#include <functional>
#include <windows.h>
#include <wrl/client.h>
#include <WebView2.h>

using Microsoft::WRL::ComPtr;

namespace {
// MinGW 的 WRL 不提供 Callback 工厂，且无法从 MIDL_INTERFACE 提取 UUID。
// IID 取自 WebView2.h。仅在注册阶段持有临时引用，此后由 WebView2 管理回调。
template <class Interface, class Signature = decltype(&Interface::Invoke)> class Handler;
template <class Interface, class... Args>
class Handler<Interface, HRESULT (STDMETHODCALLTYPE Interface::*)(Args...)> final : public Interface {
public:
    Handler(const char *id, std::function<void(Args...)> fn)
        : iid(QUuid::fromString(id)), call(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID requested, void **result) override {
        if (!result)
            return E_POINTER;
        *result = nullptr;
        if (requested != IID_IUnknown && requested != iid)
            return E_NOINTERFACE;
        *result = static_cast<Interface *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto count = --refs;
        if (!count)
            delete this;
        return count;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override {
        call(args...);
        return S_OK;
    }

private:
    std::atomic<ULONG> refs{1};
    const GUID iid;
    const std::function<void(Args...)> call;
};

template <class I, class F> ComPtr<I> callback(const char *iid, F fn) {
    ComPtr<I> result;
    result.Attach(new Handler<I>(iid, std::move(fn)));
    return result;
}

// WebView2 返回的字符串由 COM 分配。先限定长度，避免为无效消息再分配大块内存。
struct WebString {
    LPWSTR value = nullptr;
    ~WebString() { CoTaskMemFree(value); }
    bool local() const { return value && wcscmp(value, L"about:blank") == 0; }
};

QByteArray readPreview(IStream *stream) {
    STATSTG info{};
    if (FAILED(stream->Stat(&info, STATFLAG_NONAME)) || !info.cbSize.QuadPart ||
        info.cbSize.QuadPart > 32 * 1024 * 1024 ||
        FAILED(stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_SET, nullptr)))
        return {};
    const auto size = info.cbSize.LowPart;
    QByteArray bytes(size, Qt::Uninitialized);
    ULONG read = 0;
    if (FAILED(stream->Read(bytes.data(), size, &read)) || read != size)
        return {};
    return bytes;
}
} // namespace

class WebHost::State final : public QObject {
public:
    explicit State(WebHost *host) : host(host) {
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this, [this] { fail("网页工作台启动超时"); });
    }
    ~State() override {
        stopped = true;
        closeView();
        if (initialized)
            CoUninitialize();
    }

    void start(const QString &html) {
        if (html.isEmpty() || html.size() > 1024 * 1024)
            return fail("工作台页面为空或超出内嵌文档大小限制");
        initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        if (!initialized)
            return fail("无法初始化 WebView2 窗口线程");

        // 只加载与程序一同部署的加载器，浏览器数据写入当前用户的应用目录。
        const auto dll = QCoreApplication::applicationDirPath() + "/WebView2Loader.dll";
        using Create = decltype(&CreateCoreWebView2EnvironmentWithOptions);
        auto create =
            reinterpret_cast<Create>(QLibrary::resolve(dll, "CreateCoreWebView2EnvironmentWithOptions"));
        if (!create)
            return fail("未能加载 WebView2Loader.dll");
        auto dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (dir.isEmpty() || !QDir().mkpath(dir + "/WebView2"))
            return fail("无法创建 WebView2 用户目录");
        const auto path = QDir::toNativeSeparators(dir + "/WebView2").toStdWString();
        timeout.start(15000);
        const QPointer<State> self(this);
        const auto created = callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            "4e8a3389-c9d8-4bd2-b6b5-124fee6cc14d", [self, html](HRESULT hr, ICoreWebView2Environment *env) {
                if (!self || self->stopped)
                    return;
                if (FAILED(hr) || !env)
                    return self->fail("WebView2 运行环境不可用", hr);
                self->createController(env, html);
            });
        const auto hr = create(nullptr, path.c_str(), nullptr, created.Get());
        if (FAILED(hr))
            fail("无法启动 WebView2 运行环境", hr);
    }

    void sync() {
        if (!controller || stopped)
            return;
        // 控制器要求 HWND 客户区的物理像素，直接查询可避免分数缩放时的舍入误差。
        RECT bounds{};
        if (GetClientRect(hwnd(), &bounds))
            controller->put_Bounds(bounds);
        controller->NotifyParentWindowPositionChanged();
        controller->put_IsVisible(host->isVisible() && !host->window()->isMinimized());
    }

    void send(const QJsonObject &object) {
        if (!ready || stopped)
            return;
        const auto json = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
        const auto hr = view->PostWebMessageAsJson(reinterpret_cast<LPCWSTR>(json.utf16()));
        if (FAILED(hr))
            fail("网页工作台通信中断", hr);
    }

    void capturePreview() {
        ComPtr<IStream> stream;
        if (!ready || stopped || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf())))
            return emit host->previewReady({});
        const QPointer<State> self(this);
        const auto done = callback<ICoreWebView2CapturePreviewCompletedHandler>(
            "697e05e9-3d8f-45fa-96f4-8ffe1ededaf5", [self, stream](HRESULT hr) {
                if (!self || self->stopped)
                    return;
                // 回到 Qt 事件循环再通知调用方，避免结束程序时在 COM 回调内销毁控制器。
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, stream, hr] {
                        if (self && !self->stopped)
                            emit self->host->previewReady(SUCCEEDED(hr) ? readPreview(stream.Get())
                                                                        : QByteArray{});
                    },
                    Qt::QueuedConnection);
            });
        if (FAILED(view->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.Get(),
                                        done.Get())))
            emit host->previewReady({});
    }

private:
    HWND hwnd() const { return reinterpret_cast<HWND>(host->winId()); }
    void closeView() {
        timeout.stop();
        if (controller)
            controller->Close();
        view.Reset();
        controller.Reset();
    }
    void fail(QString reason, HRESULT hr = S_OK) {
        if (stopped)
            return;
        stopped = true;
        if (FAILED(hr))
            reason += QString(" (0x%1)").arg(quint32(hr), 8, 16, QChar('0'));
        // Close 可能释放当前正在执行的 COM 回调，等事件返回后再关闭并通知宿主窗口。
        QMetaObject::invokeMethod(
            this,
            [this, reason] {
                closeView();
                emit host->failed(reason);
            },
            Qt::QueuedConnection);
    }

    void createController(ICoreWebView2Environment *env, const QString &html) {
        const QPointer<State> self(this);
        const auto created = callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            "6c4819f3-c9b7-4260-8127-c9f5bde7f68c", [self, html](HRESULT hr, ICoreWebView2Controller *c) {
                if (!self || self->stopped) {
                    if (c)
                        c->Close();
                    return;
                }
                if (FAILED(hr) || !c)
                    return self->fail("创建网页窗口失败", hr);
                self->controller = c;
                if (FAILED(c->get_CoreWebView2(self->view.GetAddressOf())) || !self->configure())
                    return self->fail("网页工作台初始化失败");
                self->sync();
                // 部分运行时先报告编码后的内部地址，文档提交后的源仍是 about:blank。
                // 仅匹配本次 NavigateToString 的完整内容，不能放行任意 data: 地址。
                self->initialUrl = "data:text/html;charset=utf-8;base64," + html.toUtf8().toBase64();
                const auto result = self->view->NavigateToString(reinterpret_cast<LPCWSTR>(html.utf16()));
                if (FAILED(result))
                    self->fail("无法载入工作台页面", result);
            });
        const auto hr = env->CreateCoreWebView2Controller(hwnd(), created.Get());
        if (FAILED(hr))
            fail("创建网页窗口失败", hr);
    }

    bool configure() {
        ComPtr<ICoreWebView2Settings> settings;
        if (!view || FAILED(view->get_Settings(settings.GetAddressOf())) ||
            FAILED(settings->put_AreHostObjectsAllowed(FALSE)) ||
            FAILED(settings->put_IsWebMessageEnabled(TRUE)))
            return false;
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_AreDefaultScriptDialogsEnabled(FALSE);
        settings->put_IsZoomControlEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        settings->put_IsBuiltInErrorPageEnabled(FALSE);
        ComPtr<ICoreWebView2Settings3> extra;
        const GUID settings3 = QUuid::fromString("fdb5ab74-af33-4854-84f0-0a631deb5eba");
        if (SUCCEEDED(settings->QueryInterface(settings3, reinterpret_cast<void **>(extra.GetAddressOf()))))
            extra->put_AreBrowserAcceleratorKeysEnabled(FALSE);

        // NavigateToString 的源是 about:blank，嵌入文档不允许再跳转或新开窗口。
        const QPointer<State> self(this);
        const auto navigation = callback<ICoreWebView2NavigationStartingEventHandler>(
            "9adbe429-f36d-432b-9ddc-f8881fbd76e3", [self](auto *, auto *args) {
                WebString url;
                if (!self || self->stopped || self->navigated || FAILED(args->get_Uri(&url.value)) ||
                    !url.value ||
                    (!url.local() && QStringView(url.value) != QLatin1StringView(self->initialUrl))) {
                    args->put_Cancel(TRUE);
                    return;
                }
                self->navigated = true;
                self->initialUrl.clear();
            });
        const auto frame = callback<ICoreWebView2NavigationStartingEventHandler>(
            "9adbe429-f36d-432b-9ddc-f8881fbd76e3", [](auto *, auto *args) { args->put_Cancel(TRUE); });
        const auto popup = callback<ICoreWebView2NewWindowRequestedEventHandler>(
            "d4c185fe-c81c-4989-97af-2d3fa7ab5651", [](auto *, auto *args) { args->put_Handled(TRUE); });
        const auto permission = callback<ICoreWebView2PermissionRequestedEventHandler>(
            "15e1c6a3-c72a-4df3-91d7-d097fbec6bfd",
            [](auto *, auto *args) { args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY); });
        const auto incoming = callback<ICoreWebView2WebMessageReceivedEventHandler>(
            "57213f19-00e6-49fa-8e07-898ea01ecbd2", [self](auto *, auto *args) {
                if (self && !self->stopped)
                    self->receive(args);
            });
        const auto failure = callback<ICoreWebView2ProcessFailedEventHandler>(
            "79e0aea4-990b-42d9-aa1d-0fcc2e5bc7f1", [self](auto *, auto *args) {
                COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                if (self && SUCCEEDED(args->get_ProcessFailedKind(&kind)) &&
                    (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                     kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED))
                    self->fail("网页进程已退出");
            });
        // 所有订阅与控制器同寿命，Close 会注销事件。回调只弱引用当前窗口。
        EventRegistrationToken token{};
        return SUCCEEDED(view->add_NavigationStarting(navigation.Get(), &token)) &&
               SUCCEEDED(view->add_FrameNavigationStarting(frame.Get(), &token)) &&
               SUCCEEDED(view->add_NewWindowRequested(popup.Get(), &token)) &&
               SUCCEEDED(view->add_PermissionRequested(permission.Get(), &token)) &&
               SUCCEEDED(view->add_WebMessageReceived(incoming.Get(), &token)) &&
               SUCCEEDED(view->add_ProcessFailed(failure.Get(), &token));
    }

    void receive(ICoreWebView2WebMessageReceivedEventArgs *args) {
        // 按 UTF-16 代码单元限定消息总长，为正文和 JSON 转义预留空间。
        constexpr size_t maxMessage = 512 * 1024;
        WebString source, data;
        if (FAILED(args->get_Source(&source.value)) || !source.local() ||
            FAILED(args->get_WebMessageAsJson(&data.value)) || !data.value || wcslen(data.value) > maxMessage)
            return;
        const auto object = QJsonDocument::fromJson(QString::fromWCharArray(data.value).toUtf8()).object();
        const auto type = object.value("type").toString();
        if (type.isEmpty() || pending >= 64)
            return;
        if (!ready) {
            if (type != "ready")
                return;
            ready = navigated = true;
            initialUrl.clear();
            timeout.stop();
        }
        // 业务动作可打开原生文件选择框，需要在 COM 事件返回后处理，避免嵌套消息循环。
        ++pending;
        QMetaObject::invokeMethod(
            this,
            [this, object] {
                --pending;
                if (!stopped)
                    emit host->message(object);
            },
            Qt::QueuedConnection);
    }

    WebHost *const host;
    QTimer timeout;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    QByteArray initialUrl;
    int pending = 0;
    bool initialized = false, stopped = false, navigated = false, ready = false;
};

WebHost::WebHost(QWidget *parent) : QWidget(parent) {}
WebHost::~WebHost() = default;

void WebHost::start(const QString &html) {
    if (state)
        return;
    setAttribute(Qt::WA_NativeWindow);
    window()->installEventFilter(this);
    state = std::make_unique<State>(this);
    state->start(html);
}

void WebHost::send(const QJsonObject &object) {
    if (state)
        state->send(object);
}

void WebHost::capturePreview() {
    if (state)
        state->capturePreview();
    else
        emit previewReady({});
}

bool WebHost::event(QEvent *event) {
    const auto handled = QWidget::event(event);
    if (state && (event->type() == QEvent::Show || event->type() == QEvent::Hide ||
                  event->type() == QEvent::Move || event->type() == QEvent::Resize))
        state->sync();
    return handled;
}

bool WebHost::eventFilter(QObject *object, QEvent *event) {
    if (state && (event->type() == QEvent::Move || event->type() == QEvent::WindowStateChange ||
                  event->type() == QEvent::ScreenChangeInternal))
        state->sync();
    return QWidget::eventFilter(object, event);
}
