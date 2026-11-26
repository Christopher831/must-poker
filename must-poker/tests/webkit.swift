// webkit.swift —— 用 macOS 自带的 WebKit（Safari、iPhone 用的内核）开页面，按行收发 JSON，由 webkit.mjs 驱动。
// 窗口放在屏幕外面，不抢焦点，不碰 Safari 的任何数据。
import AppKit
import WebKit

func reply(_ o: [String: Any]) {
    guard let d = try? JSONSerialization.data(withJSONObject: o) else { return }
    FileHandle.standardOutput.write(d + Data([10]))
}

final class OffWindow: NSWindow {
    override func constrainFrameRect(_ r: NSRect, to s: NSScreen?) -> NSRect { r }   // 不许系统把它挪回屏幕里
    override var canBecomeKey: Bool { true }
}

// 把脚本错误、CSP 拦截报出来。/healthz 是纯文本，WebKit 自己套的 <pre style> 会被我们的 CSP 拦下，不算
let hooks = """
const say = (s) => webkit.messageHandlers.log.postMessage(String(s));
addEventListener('error', (e) => say(e.error?.stack ?? e.message ?? e.target?.src ?? e), true);
addEventListener('unhandledrejection', (e) => say(e.reason?.stack ?? e.reason));
addEventListener('securitypolicyviolation', (e) => { if (location.pathname !== '/healthz') say('CSP ' + e.violatedDirective + ' ' + e.target?.outerHTML?.slice(0, 120)); });
const ce = console.error; console.error = (...a) => { say(a.join(' ')); ce(...a); };
"""

final class Page: NSObject, WKNavigationDelegate, WKScriptMessageHandler {
    let id: Int, web: WKWebView, win: OffWindow

    init(id: Int, store: WKWebsiteDataStore, w: Double, h: Double, ua: String?) {
        self.id = id
        let c = WKWebViewConfiguration()
        c.websiteDataStore = store
        c.preferences.inactiveSchedulingPolicy = .none
        c.userContentController.addUserScript(WKUserScript(source: "{\(hooks)}", injectionTime: .atDocumentStart, forMainFrameOnly: true))
        web = WKWebView(frame: NSRect(x: 0, y: 0, width: w, height: h), configuration: c)
        win = OffWindow(contentRect: NSRect(x: -30000, y: -30000, width: w, height: h), styleMask: [.borderless], backing: .buffered, defer: false)
        super.init()
        c.userContentController.add(self, name: "log")
        win.isReleasedWhenClosed = false
        win.contentView = web
        // 窗口在屏幕外，不关掉遮挡检测的话，页面会被当成看不见，动画和定时器都会变慢
        if web.responds(to: Selector(("_setWindowOcclusionDetectionEnabled:"))) { web.setValue(false, forKey: "windowOcclusionDetectionEnabled") }
        if let ua { web.customUserAgent = ua }
        web.navigationDelegate = self
        win.orderBack(nil)
        win.makeFirstResponder(web)
    }

    func userContentController(_ c: WKUserContentController, didReceive m: WKScriptMessage) { reply(["event": "error", "page": id, "text": "\(m.body)"]) }
    func webView(_ w: WKWebView, didFailProvisionalNavigation n: WKNavigation!, withError e: Error) { reply(["event": "nav", "page": id, "text": e.localizedDescription]) }
    func webViewWebContentProcessDidTerminate(_ w: WKWebView) { reply(["event": "error", "page": id, "text": "网页进程崩溃"]) }

    func click(_ x: Double, _ y: Double) {          // 真的鼠标事件，不是脚本里的 el.click()
        let p = NSPoint(x: x, y: Double(web.bounds.height) - y)
        func ev(_ t: NSEvent.EventType, _ n: Int) -> NSEvent {
            NSEvent.mouseEvent(with: t, location: p, modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: win.windowNumber,
                               context: nil, eventNumber: 0, clickCount: n, pressure: t == .leftMouseDown ? 1 : 0)!
        }
        web.mouseMoved(with: ev(.mouseMoved, 0))
        web.mouseDown(with: ev(.leftMouseDown, 1))
        web.mouseUp(with: ev(.leftMouseUp, 1))
    }
}

var stores: [Int: WKWebsiteDataStore] = [:], pages: [Int: Page] = [:], nextId = 0

func handle(_ m: [String: Any]) {
    let id = m["id"] as! Int
    func num(_ k: String) -> Double { (m[k] as? NSNumber)?.doubleValue ?? 0 }
    func ok(_ v: Any = NSNull()) { reply(["id": id, "result": v]) }
    func bad(_ s: String) { reply(["id": id, "error": s]) }
    switch m["cmd"] as! String {
    case "quit": exit(0)
    case "context": nextId += 1; stores[nextId] = .nonPersistent(); return ok(nextId)
    case "page":
        nextId += 1
        pages[nextId] = Page(id: nextId, store: stores[m["ctx"] as! Int]!, w: num("width"), h: num("height"), ua: m["ua"] as? String)
        return ok(nextId)
    default: break
    }
    guard let p = pages[m["page"] as! Int] else { return bad("没有这一页") }
    switch m["cmd"] as! String {
    case "goto": p.web.load(URLRequest(url: URL(string: m["url"] as! String)!)); ok()
    case "reload": p.web.reload(); ok()
    case "click": p.click(num("x"), num("y")); ok()
    case "size":
        p.win.setFrame(NSRect(x: -30000, y: -30000, width: num("width"), height: num("height")), display: true)
        p.web.frame = NSRect(x: 0, y: 0, width: num("width"), height: num("height"))
        ok()
    case "close":
        p.win.orderOut(nil); p.win.contentView = nil; p.web.stopLoading()
        p.web.configuration.userContentController.removeAllScriptMessageHandlers()
        pages[p.id] = nil
        ok()
    case "eval":
        p.web.callAsyncJavaScript("const v = await (\(m["js"] as! String)); return JSON.stringify(v === undefined ? null : v);", arguments: [:], in: nil, in: .page) { r in
            switch r {
            case .success(let v): ok(v as? String ?? "null")
            case .failure(let e): bad("\((e as NSError).userInfo["WKJavaScriptExceptionMessage"] ?? e.localizedDescription)")
            }
        }
    case "shot":
        p.web.takeSnapshot(with: nil) { img, e in
            guard let t = img?.tiffRepresentation, let d = NSBitmapImageRep(data: t)?.representation(using: .png, properties: [:]) else { return bad("截不了图 \(String(describing: e))") }
            try? d.write(to: URL(fileURLWithPath: m["path"] as! String))
            ok()
        }
    default: bad("不认识的命令")
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.accessory)             // 不在程序坞里出现
Thread.detachNewThread {
    while let l = readLine() {
        guard let m = try? JSONSerialization.jsonObject(with: Data(l.utf8)) as? [String: Any] else { continue }
        DispatchQueue.main.async { handle(m) }
    }
    exit(0)                                     // 驱动它的脚本没了，跟着退出
}
reply(["event": "ready", "page": 0, "text": ProcessInfo.processInfo.operatingSystemVersionString])
app.run()
