#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include "web_host.h"
#include "app/operation_log.h"
#include <QEvent>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>

// Only this one URL is served. No access to the filesystem or a local HTTP server is needed.
static NSString *const dashboardUrl = @"wavetrace://workbench/index.html";
static NSString *const messageName = @"waveTrace";

@interface WTWebDelegate : NSObject <WKURLSchemeHandler, WKNavigationDelegate, WKUIDelegate, WKScriptMessageHandler>
@property(nonatomic, weak) WKWebView *view;
@property(nonatomic, strong) NSData *document;
@property(nonatomic, copy) void (^incoming)(NSString *);
@property(nonatomic, copy) void (^failure)(NSString *);
@property(nonatomic) BOOL navigating;
@end

@implementation WTWebDelegate
- (void)webView:(WKWebView *)view startURLSchemeTask:(id<WKURLSchemeTask>)task {
    NSData *data = self.document;
    if (view != self.view || !data || ![task.request.URL.absoluteString isEqualToString:dashboardUrl]) {
        [task didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorUnsupportedURL userInfo:nil]];
        return;
    }
    self.document = nil;
    NSURLResponse *response = [[NSURLResponse alloc] initWithURL:task.request.URL MIMEType:@"text/html"
                                          expectedContentLength:static_cast<long long>(data.length)
                                               textEncodingName:@"UTF-8"];
    [task didReceiveResponse:response];
    [task didReceiveData:data];
    [task didFinish];
}

- (void)webView:(WKWebView *)view stopURLSchemeTask:(id<WKURLSchemeTask>)task {
    // The resource is delivered synchronously, with no pending IO to cancel.
}

- (void)webView:(WKWebView *)view decidePolicyForNavigationAction:(WKNavigationAction *)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    const bool initial = view == self.view && !self.navigating && action.targetFrame.isMainFrame &&
                         action.navigationType == WKNavigationTypeOther &&
                         [action.request.URL.absoluteString isEqualToString:dashboardUrl];
    if (initial)
        self.navigating = YES;
    decide(initial ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}

- (WKWebView *)webView:(WKWebView *)view createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration
    forNavigationAction:(WKNavigationAction *)action windowFeatures:(WKWindowFeatures *)features {
    return nil;
}

- (void)webView:(WKWebView *)view requestMediaCapturePermissionForOrigin:(WKSecurityOrigin *)origin
    initiatedByFrame:(WKFrameInfo *)frame type:(WKMediaCaptureType)type
    decisionHandler:(void (^)(WKPermissionDecision))decide {
    decide(WKPermissionDecisionDeny);
}

- (void)webView:(WKWebView *)view didFailProvisionalNavigation:(WKNavigation *)nav withError:(NSError *)error {
    if (self.failure && error.code != NSURLErrorCancelled)
        self.failure(@"无法加载内置页面");
}

- (void)webView:(WKWebView *)view didFailNavigation:(WKNavigation *)nav withError:(NSError *)error {
    if (self.failure && error.code != NSURLErrorCancelled)
        self.failure(@"内置页面加载中断");
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView *)view {
    if (self.failure)
        self.failure(@"网页进程已退出");
}

- (void)userContentController:(WKUserContentController *)controller didReceiveScriptMessage:(WKScriptMessage *)msg {
    if (!self.incoming || !self.view || msg.webView != self.view || !msg.frameInfo.isMainFrame ||
        ![msg.frameInfo.request.URL.absoluteString isEqualToString:dashboardUrl] ||
        ![msg.name isEqualToString:messageName] || ![msg.body isKindOfClass:NSString.class])
        return;
    self.incoming(msg.body);
}
@end

// Qt's app menu need not contain an Edit menu. Pass standard editing commands to the
// focused WebKit responder, without reading the pasteboard from JavaScript.
@interface WTWebView : WKWebView
@end

@implementation WTWebView
- (BOOL)performKeyEquivalent:(NSEvent *)event {
    NSResponder *responder = self.window.firstResponder;
    const auto modifiers = event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                                                   NSEventModifierFlagOption | NSEventModifierFlagShift);
    if (modifiers == NSEventModifierFlagCommand && [responder isKindOfClass:NSView.class] &&
        [(NSView *)responder isDescendantOf:self]) {
        NSString *key = event.charactersIgnoringModifiers.lowercaseString;
        SEL action = nullptr;
        if ([key isEqualToString:@"c"]) action = @selector(copy:);
        else if ([key isEqualToString:@"v"]) action = @selector(paste:);
        else if ([key isEqualToString:@"x"]) action = @selector(cut:);
        else if ([key isEqualToString:@"a"]) action = @selector(selectAll:);
        if (action && [NSApp sendAction:action to:nil from:self])
            return YES;
    }
    return [super performKeyEquivalent:event];
}
@end

class WebHost::State final : public QObject {
public:
    explicit State(WebHost *host) : host(host) {
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this, [this] { fail("网页工作台启动超时"); });
    }

    ~State() override {
        stopped = true;
        delegate.incoming = nil;
        delegate.failure = nil;
        view.navigationDelegate = nil;
        view.UIDelegate = nil;
        [view.configuration.userContentController removeScriptMessageHandlerForName:messageName];
        [view stopLoading];
        [view removeFromSuperview];
    }

    void start(const QString &html) {
        if (html.isEmpty() || html.size() > 1024 * 1024)
            return fail("工作台页面为空或超出内嵌文档大小限制");
        NSView *container = (__bridge NSView *)reinterpret_cast<void *>(host->winId());
        if (!container)
            return fail("无法创建原生窗口");

        const QPointer<State> weak(this);
        delegate = [[WTWebDelegate alloc] init];
        delegate.document = html.toUtf8().toNSData();
        delegate.incoming = ^(NSString *json) {
            if (weak)
                weak->receive(json);
        };
        delegate.failure = ^(NSString *reason) {
            if (weak)
                weak->fail(QString::fromNSString(reason));
        };

        // Install the existing WebView2-shaped bridge before the first embedded script.
        NSString *bootstrap = [NSString stringWithUTF8String:R"JS(
            (() => {
                const webview = new EventTarget();
                webview.platform = 'mac';
                webview.postMessage = message => {
                    const json = JSON.stringify(message);
                    const limit = message.type === 'http' && message.action === 'send' ? 7 * 1024 * 1024 : 524288;
                    if (json.length <= limit) window.webkit.messageHandlers.waveTrace.postMessage(json);
                };
                window.chrome = window.chrome || {};
                Object.defineProperty(window.chrome, 'webview', {value:webview});
            })();
        )JS"];
        WKWebViewConfiguration *config = [[WKWebViewConfiguration alloc] init];
        config.websiteDataStore = WKWebsiteDataStore.nonPersistentDataStore;
        config.preferences.javaScriptCanOpenWindowsAutomatically = NO;
        [config setURLSchemeHandler:delegate forURLScheme:@"wavetrace"];
        [config.userContentController addScriptMessageHandler:delegate name:messageName];
        [config.userContentController addUserScript:[[WKUserScript alloc] initWithSource:bootstrap
            injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
        view = [[WTWebView alloc] initWithFrame:container.bounds configuration:config];
        if (!view)
            return fail("无法创建 WebKit 窗口");
        delegate.view = view;
        view.navigationDelegate = delegate;
        view.UIDelegate = delegate;
        view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        view.allowsBackForwardNavigationGestures = NO;
        view.allowsMagnification = NO;
        [container addSubview:view];
        sync();
        [container.window makeFirstResponder:view];
        timeout.start(15000);
        NSURLRequest *request = [NSURLRequest requestWithURL:[NSURL URLWithString:dashboardUrl]];
        if (![view loadRequest:request])
            fail("无法启动内置页面");
    }

    void sync() {
        if (!view || stopped || host->width() <= 0 || host->height() <= 0)
            return;
        const double zoom = qMin(1.0, qMin(double(host->width()) / compactSize.width(),
                                           double(host->height()) / compactSize.height()));
        if (!qFuzzyCompare(zoom, double(view.pageZoom)))
            view.pageZoom = zoom;
    }

    void send(const QJsonObject &object) {
        if (!ready || stopped)
            return;
        // Pass payloads as arguments, never as executable source or object literals.
        NSString *json = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)).toNSString();
        const QPointer<State> weak(this);
        [view callAsyncJavaScript:@"chrome.webview.dispatchEvent(new MessageEvent('message', {data:JSON.parse(json)}));"
            arguments:@{@"json":json} inFrame:nil inContentWorld:WKContentWorld.pageWorld
            completionHandler:^(id result, NSError *error) {
                if (error && weak)
                    weak->fail("网页工作台通信中断");
            }];
    }

private:
    void receive(NSString *json) {
        if (stopped || pending >= 64 || json.length > maxHttpMessage)
            return;
        const auto object = QJsonDocument::fromJson(QString::fromNSString(json).toUtf8()).object();
        const auto type = object.value("type").toString();
        if (type.isEmpty() || !allowedSize(json.length, object) || (!ready && type != "ready") || (ready && type == "ready"))
            return;
        if (!ready) {
            ready = true;
            timeout.stop();
        }
        // As on Windows, let the WebKit callback finish before entering a native modal event loop.
        ++pending;
        QMetaObject::invokeMethod(this, [this, object] {
            --pending;
            if (!stopped)
                emit host->message(object);
        }, Qt::QueuedConnection);
    }

    void fail(const QString &reason) {
        if (stopped)
            return;
        stopped = true;
        timeout.stop();
        OperationLog::record(QStringLiteral("界面运行时故障"),
                             {{"stage", ready ? "running" : "loading"}, {"reason", reason}});
        QMetaObject::invokeMethod(this, [this, reason] { emit host->failed(reason); }, Qt::QueuedConnection);
    }

    WebHost *const host;
    QTimer timeout;
    WKWebView *view = nil;
    WTWebDelegate *delegate = nil;
    int pending = 0;
    bool ready = false, stopped = false;
};

WebHost::WebHost(QWidget *parent) : QWidget(parent) {}
WebHost::~WebHost() = default;

void WebHost::start(const QString &html) {
    if (state)
        return;
    setAttribute(Qt::WA_NativeWindow);
    state = std::make_unique<State>(this);
    state->start(html);
}

void WebHost::send(const QJsonObject &object) {
    if (state)
        state->send(object);
}

bool WebHost::event(QEvent *event) {
    const auto handled = QWidget::event(event);
    if (state && (event->type() == QEvent::Show || event->type() == QEvent::Resize))
        state->sync();
    return handled;
}
