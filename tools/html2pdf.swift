// html2pdf IN.html OUT.pdf: the page laid out 794 CSS px wide (A4 at 96 dpi), made one tall PDF by
// WebKit, then cut into A4 pages every 1123 px (the HTML's pages are blocks exactly that high).
import AppKit
import WebKit
let W: CGFloat = 794, H: CGFloat = 1123
class D: NSObject, WKNavigationDelegate {
    let out: URL; init(_ o: URL) { out = o }
    func webView(_ w: WKWebView, didFinish n: WKNavigation!) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
            w.evaluateJavaScript("[...document.querySelectorAll('.page')].map((p,i)=>p.scrollHeight>p.clientHeight+1?(i+1)+':'+(p.scrollHeight-p.clientHeight):'').filter(x=>x).join(' ')") { r, _ in
                if let o = r as? String, !o.isEmpty { print("overflowing pages (page:px over): \(o)") }
            }
            w.evaluateJavaScript("document.documentElement.scrollHeight") { r, _ in
                let total = CGFloat((r as? Double) ?? Double(H))
                w.frame = NSRect(x: 0, y: 0, width: W, height: total)
                // A page at a time: a PDF page can't be taller than 200 inches.
                let n = Int((total / H).rounded())
                var media = CGRect(x: 0, y: 0, width: 595.28, height: 841.89)
                let ctx = CGContext(self.out as CFURL, mediaBox: &media, nil)!
                func one(_ i: Int) {
                    if i == n { ctx.closePDF(); print("pages: \(n)"); exit(0) }
                    let cfg = WKPDFConfiguration(); cfg.rect = CGRect(x: 0, y: CGFloat(i) * H, width: W, height: H)
                    w.createPDF(configuration: cfg) { res in
                        guard case .success(let data) = res,
                              let doc = CGPDFDocument(CGDataProvider(data: data as CFData)!),
                              let src = doc.page(at: 1) else { print("createPDF failed at page \(i + 1)"); exit(1) }
                        let box = src.getBoxRect(.mediaBox)
                        ctx.beginPDFPage(nil)
                        ctx.saveGState()
                        ctx.scaleBy(x: media.width / box.width, y: media.height / box.height)
                        ctx.drawPDFPage(src)
                        ctx.restoreGState()
                        ctx.endPDFPage()
                        one(i + 1)
                    }
                }
                one(0)
            }
        }
    }
}
let a = CommandLine.arguments
let app = NSApplication.shared
let wv = WKWebView(frame: NSRect(x: 0, y: 0, width: W, height: H))
let d = D(URL(fileURLWithPath: a[2]))
wv.navigationDelegate = d
let inURL = URL(fileURLWithPath: a[1])
wv.loadFileURL(inURL, allowingReadAccessTo: inURL.deletingLastPathComponent())
app.run()
