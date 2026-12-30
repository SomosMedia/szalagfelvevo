// Szalagfelvevő – saját felvevő program az Elgato Video Capture eszközhöz
// Közvetlenül olvassa az eszközt (emcap driver), tömörítetlen képből kódol ffmpeg-gel.

import SwiftUI
import AppKit
import AVFoundation
import AVKit
import CoreMedia
import CoreVideo

// MARK: - Hangos bemondás

/// Felvétel végén bemondja, melyik munkaállomás végzett (vagy állt le hibával).
/// A Mac saját beszédhangját használja (internet nélkül is megy).
final class Announcer {
    static let shared = Announcer()
    private let synth = AVSpeechSynthesizer()

    static func voice(_ lang: String) -> AVSpeechSynthesisVoice? {
        let all = AVSpeechSynthesisVoice.speechVoices().filter { $0.language.hasPrefix(lang) }
        return all.max { a, b in a.quality.rawValue < b.quality.rawValue } ?? AVSpeechSynthesisVoice(language: lang == "hu" ? "hu-HU" : "en-US")
    }
    static var hasHungarian: Bool { AVSpeechSynthesisVoice.speechVoices().contains { $0.language.hasPrefix("hu") } }

    /// "2" → "2-es", "3" → "3-as", "5" → "5-ös", "6" → "6-os" (1–99)
    static func huNumber(_ n: Int) -> String {
        let ones = ["", "es", "es", "as", "es", "ös", "os", "es", "as", "es"]
        let tens = ["", "es", "as", "as", "es", "es", "as", "es", "as", "es"]
        let suf = n % 10 != 0 ? ones[n % 10] : (n == 100 ? "as" : tens[(n / 10) % 10])
        return "\(n)-\(suf)"
    }
    /// névelő: „az 1-es”, „az 5-ös”, „az 50-es”, egyébként „a”
    static func huArticle(_ n: Int) -> String { (n == 1 || n == 5 || (50...59).contains(n)) ? "az" : "a" }

    /// „2”, „2-es”, „2. gép”, „Workstation 2”, „2-es munkaállomás” → 2; egyéb név → nil
    static func stationNumber(_ name: String) -> Int? {
        let digits = name.filter { $0.isNumber }
        guard let n = Int(digits), (1...99).contains(n) else { return nil }
        var rest = name.lowercased().filter { !$0.isNumber }
        for w in ["munkaállomás", "munkaallomas", "workstation", "station", "gép", "gep", "számú", "es", "as", "os", "ös", "-", ".", " "] {
            rest = rest.replacingOccurrences(of: w, with: "")
        }
        return rest.isEmpty ? n : nil
    }

    /// Rövid név a címsorba: „2-es munkaállomás” vagy a beírt név
    static func label(_ raw: String) -> String {
        let name = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        if let n = stationNumber(name) { return "\(huNumber(n)) munkaállomás" }
        return name
    }

    static func text(name raw: String, english: Bool, problem: Bool) -> String {
        let name = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        let num = stationNumber(name)
        if english {
            let who = num.map { "Workstation \($0)" } ?? (name.isEmpty ? "The tape recorder" : name)
            return problem ? "Attention! \(who) stopped recording because of an error." : "\(who) has finished."
        }
        let who: String
        if let n = num { who = "\(huArticle(n)) \(huNumber(n)) munkaállomás" }
        else if name.isEmpty { who = "a szalagfelvevő" }
        else { who = name }
        return problem ? "Figyelem! Hiba miatt leállt a felvétel: \(who)." : "Végzett \(who)."
    }

    func announce(name: String, english: Bool, problem: Bool, repeats: Int = 2) {
        let useEnglish = english || !Self.hasHungarian
        let t = Self.text(name: name, english: useEnglish, problem: problem)
        Log.write("Bemondás: \(t)" + (english || Self.hasHungarian ? "" : " (nincs magyar hang, angolul)"))
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.2) { [self] in   // a csengés után
            synth.stopSpeaking(at: .immediate)
            for i in 0..<max(1, repeats) {
                let u = AVSpeechUtterance(string: t)
                u.voice = Self.voice(useEnglish ? "en" : "hu")
                u.rate = AVSpeechUtteranceDefaultSpeechRate * 0.95
                if i > 0 { u.preUtteranceDelay = 1.0 }
                synth.speak(u)
            }
        }
    }
}

// MARK: - Segédek

enum Tools {
    /// Saját (a programmal együtt telepített) ffmpeg helye; frissítéskor sem vész el.
    static let supportFFmpeg = FileManager.default.homeDirectoryForCurrentUser
        .appendingPathComponent("Library/Application Support/Szalagfelvevo/ffmpeg").path

    /// A pendrive-os telepítő a programba csomagolt ffmpeg-et hozza. Első indításkor átmásoljuk az
    /// Application Support mappába, mert a beépített frissítő (ffmpeg nélküli csomag) lecseréli a programot.
    /// A böngészőből letöltött telepítő „karantén” jelölése a másolt ffmpeg-re is átkerül, és a Gatekeeper
    /// ezt az önálló fájlt letiltja („Apple cannot check it…”). A saját másolatunkról mindig levesszük.
    static func unquarantineSupportFFmpeg() {
        if getxattr(supportFFmpeg, "com.apple.quarantine", nil, 0, 0, 0) >= 0 {
            let r = removexattr(supportFFmpeg, "com.apple.quarantine", 0)
            Log.write("ffmpeg karantén jelölés eltávolítva (\(r == 0 ? "ok" : "hiba \(errno)"))")
        }
    }

    static func installBundledFFmpeg() {
        defer { unquarantineSupportFFmpeg() }
        guard let b = Bundle.main.path(forResource: "ffmpeg", ofType: nil) else { return }
        let fm = FileManager.default
        let sz = { (p: String) in (try? fm.attributesOfItem(atPath: p)[.size] as? NSNumber)?.int64Value ?? -1 }
        if fm.isExecutableFile(atPath: supportFFmpeg) && sz(supportFFmpeg) == sz(b) { return }
        do {
            try fm.createDirectory(atPath: (supportFFmpeg as NSString).deletingLastPathComponent, withIntermediateDirectories: true)
            try? fm.removeItem(atPath: supportFFmpeg)
            try fm.copyItem(atPath: b, toPath: supportFFmpeg)
            _ = chmod(supportFFmpeg, 0o755)
            Log.write("ffmpeg átmásolva: \(supportFFmpeg)")
        } catch { Log.write("ffmpeg másolása sikertelen: \(error.localizedDescription)") }
    }

    static func find(_ name: String) -> String? {
        if name == "ffmpeg" {
            installBundledFFmpeg()
            if let b = Bundle.main.path(forResource: "ffmpeg", ofType: nil), FileManager.default.isExecutableFile(atPath: b) { return b }
            if FileManager.default.isExecutableFile(atPath: supportFFmpeg) { return supportFFmpeg }
        }
        for dir in ["/opt/homebrew/bin", "/usr/local/bin", "/usr/bin"] {
            let p = "\(dir)/\(name)"
            if FileManager.default.isExecutableFile(atPath: p) { return p }
        }
        return nil
    }
    static func freeBytes(_ url: URL) -> Int64 {
        if let v = try? url.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey]),
           let c = v.volumeAvailableCapacityForImportantUsage { return c }
        if let a = try? FileManager.default.attributesOfFileSystem(forPath: url.path),
           let n = a[.systemFreeSize] as? NSNumber { return n.int64Value }
        return 0
    }
    static func gb(_ b: Int64) -> String { String(format: "%.1f GB", Double(b) / 1_000_000_000) }
    /// 30 → „30 perc után”, 90 → „1,5 óra után”, 360 → „6 óra után”
    static func durationLabel(_ minutes: Int) -> String {
        if minutes < 60 { return "\(minutes) perc után" }
        let h = Double(minutes) / 60
        let t = h == h.rounded() ? String(Int(h)) : String(format: "%.1f", h).replacingOccurrences(of: ".", with: ",")
        return "\(t) óra után"
    }

    static func hms(_ s: Double) -> String {
        let t = Int(s); return String(format: "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60)
    }
    static func safeName(_ s: String) -> String {
        let bad = CharacterSet(charactersIn: "/\\:?%*|\"<>")
        let t = s.components(separatedBy: bad).joined(separator: "-").trimmingCharacters(in: .whitespaces)
        return t.isEmpty ? "Felvetel" : t
    }
}

// MARK: - Napló (~/Library/Logs/Szalagfelvevo/szalagfelvevo.log, forgatva)

enum Log {
    private static let q = DispatchQueue(label: "log")
    private static let dir = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Logs/Szalagfelvevo")
    static let url = dir.appendingPathComponent("szalagfelvevo.log")
    private static var handle: FileHandle?
    private static let maxBytes: UInt64 = 5_000_000
    private static let keep = 3
    private static let fmt: DateFormatter = {
        let f = DateFormatter(); f.locale = Locale(identifier: "en_US_POSIX"); f.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"; return f
    }()

    static func write(_ msg: String) {
        let line = "\(fmt.string(from: Date())) \(msg)\n"
        q.async {
            if handle == nil { open() }
            guard let h = handle else { return }
            h.write(line.data(using: .utf8) ?? Data())
            if h.offsetInFile > maxBytes { rotate() }
        }
    }

    private static func open() {
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        if !FileManager.default.fileExists(atPath: url.path) { FileManager.default.createFile(atPath: url.path, contents: nil) }
        handle = try? FileHandle(forWritingTo: url)
        handle?.seekToEndOfFile()
    }

    private static func rotate() {
        try? handle?.close(); handle = nil
        let fm = FileManager.default
        for i in stride(from: keep - 1, through: 1, by: -1) {
            let a = dir.appendingPathComponent("szalagfelvevo.\(i).log"), b = dir.appendingPathComponent("szalagfelvevo.\(i + 1).log")
            try? fm.removeItem(at: b); try? fm.moveItem(at: a, to: b)
        }
        let first = dir.appendingPathComponent("szalagfelvevo.1.log")
        try? fm.removeItem(at: first); try? fm.moveItem(at: url, to: first)
        open()
    }

    /// Szinkron kiírás (kilépés előtt).
    static func flush() { q.sync { try? handle?.synchronize() } }
}

// MARK: - Formátumok

enum Preset: String, CaseIterable, Identifiable {
    // A sorrend a menü sorrendje. A rawValue-k a mentett beállítások miatt változatlanok.
    case hd1080hevc, hd720hevc, h265p50, hd1080, h264p50, h264i, ffv1
    var id: String { rawValue }
    static let standard: Preset = .hd1080hevc
    var title: String {
        switch self {
        case .hd1080hevc: return "1080p HD · HEVC · 50 kép/mp (ajánlott)"
        case .hd720hevc:  return "720p HD · HEVC · 50 kép/mp"
        case .h265p50:    return "Eredeti 576p · HEVC · 50 kép/mp"
        case .hd1080:     return "1080p HD · H.264 · 50 kép/mp (régi gépekre)"
        case .h264p50:    return "Eredeti 576p · H.264 · 50 kép/mp (régi gépekre)"
        case .h264i:      return "Archív · eredeti 576i félképes · H.264"
        case .ffv1:       return "Archív · veszteségmentes FFV1 (nagyon nagy)"
        }
    }
    /// Rövid felbontás-leírás a súgóhoz.
    var size: String {
        switch self {
        case .hd1080hevc, .hd1080: return "1440×1080 képpont"
        case .hd720hevc: return "960×720 képpont"
        default: return "720×576 képpont"
        }
    }
    var estimate: String {
        switch self {
        case .hd1080hevc: return "kb. 1,7–2 GB / óra"
        case .hd720hevc:  return "kb. 1,1–1,3 GB / óra"
        case .h265p50:    return "kb. 1,1–1,3 GB / óra"
        case .hd1080:     return "kb. 2,5–3 GB / óra"
        case .h264p50:    return "kb. 2,5–3,5 GB / óra"
        case .h264i:      return "kb. 3–4 GB / óra"
        case .ffv1:       return "kb. 25–35 GB / óra"
        }
    }
    var gbPerHour: Double {
        switch self {
        case .hd1080hevc: return 2.0; case .hd720hevc: return 1.3; case .h265p50: return 1.3
        case .hd1080: return 2.8; case .h264p50: return 3.5; case .h264i: return 4; case .ffv1: return 35
        }
    }
    var isHD: Bool { self == .hd1080 || self == .hd1080hevc || self == .hd720hevc }
    var isHEVC: Bool { self == .h265p50 || self == .hd1080hevc || self == .hd720hevc }
    /// Csak a lejátszásra szánt (50p, HD) formátumoknál vágjuk le a fekete széleket; az archív formátumok érintetlenek.
    var canCrop: Bool { self != .h264i && self != .ffv1 }
    var finalExt: String { self == .ffv1 ? "mkv" : "mp4" }
    var help: String {
        switch self {
        case .hd1080hevc: return "Felskálázott HD kép enyhe zajszűréssel és élesítéssel, kis fájlméret. Lejátssza: Mac, iPhone, újabb okostévék, Windows 10/11 (esetleg az ingyenes HEVC-bővítménnyel)."
        case .hd720hevc:  return "Mint az 1080p, de kisebb HD felbontás és még kisebb fájl. Jó választás, ha a hely szűkös."
        case .h265p50:    return "A szalag eredeti felbontása, felskálázás nélkül, kis fájlméret."
        case .hd1080:     return "Ugyanaz a HD kép H.264-gyel: nagyobb fájl, de minden régi gép és TV is lejátssza."
        case .h264p50:    return "Eredeti felbontás H.264-gyel: nagyobb fájl, de minden régi gép és TV is lejátssza."
        case .h264i:      return "Az eredeti félképes jel, helyesen megjelölve. Utólagos feljavításhoz ez a legjobb kiindulás."
        case .ffv1:       return "Bitre pontos, tömörítetlen minőség. Csak ha valamit később nagyon alaposan javítani kell."
        }
    }
}

// MARK: - Capture engine (C driver + előnézet + hang)

final class CaptureEngine {
    /// Az eszközkezelő. Zárral védve; a vezérlő soron futó munkák mindig futáskor kérik le
    /// (nem előre elmentve), így a bezárás után sorra kerülő munka már nil-t lát, nem felszabadított memóriát.
    private var _dev: OpaquePointer?
    private let devLock = NSLock()
    private(set) var dev: OpaquePointer? {
        get { devLock.lock(); defer { devLock.unlock() }; return _dev }
        set { devLock.lock(); _dev = newValue; devLock.unlock() }
    }
    let displayLayer = AVSampleBufferDisplayLayer()
    private var pool: CVPixelBufferPool?
    private let previewQ = DispatchQueue(label: "preview")
    /// Soros sor az eszköz-vezérléshez. Ha egy hívás beragad (pl. alvás után halott USB),
    /// a sort elhagyjuk és újat kezdünk, így a program soha nem fagy le rajta.
    private(set) var ctlQ = DispatchQueue(label: "device-control-0")
    private var ctlGen = 0
    private let lock = NSLock()
    private var previewBusy = false
    private var peakL: Float = 0, peakR: Float = 0

    // hang monitor
    private var monitorOn = false
    private var ring = [Float](repeating: 0, count: 48000 * 2)   // interleaved, 0,5 s
    private var rHead = 0, rCount = 0
    private var engine: AVAudioEngine?

    var onLog: ((String) -> Void)?

    init() {
        displayLayer.videoGravity = .resize
        displayLayer.backgroundColor = NSColor.black.cgColor
        let attrs: [String: Any] = [
            kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_422YpCbCr8_yuvs,
            kCVPixelBufferWidthKey as String: Int(EMCAP_WIDTH),
            kCVPixelBufferHeightKey as String: Int(EMCAP_HEIGHT),
            kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any],
        ]
        CVPixelBufferPoolCreate(nil, nil, attrs as CFDictionary, &pool)
    }

    func open() -> String? {
        var err = [CChar](repeating: 0, count: 512)
        let me = Unmanaged.passUnretained(self).toOpaque()
        let logCB: emcap_log_cb = { ctx, msg in
            guard let ctx, let msg else { return }
            let e = Unmanaged<CaptureEngine>.fromOpaque(ctx).takeUnretainedValue()
            let s = String(cString: msg)
            NSLog("emcap: %@", s)
            Log.write("emcap: \(s)")
            e.onLog?(s)
        }
        // S-Video mux test mode: `defaults write local.szalagfelvevo svmode N` (0...5)
        if let m = UserDefaults.standard.object(forKey: "svmode") as? Int, (0...5).contains(m) {
            setenv("EMCAP_SVMODE", String(m), 1)
        } else if let m = UserDefaults.standard.string(forKey: "svmode"), let n = Int(m), (0...5).contains(n) {
            setenv("EMCAP_SVMODE", String(n), 1)
        }
        guard let d = emcap_open(logCB, me, &err, err.count) else { return String(cString: err) }
        dev = d
        return nil
    }

    /// norm: 1 = PAL, 2 = SECAM
    func initDevice(input: Int, norm: Int) -> Bool {
        guard let dev else { return false }
        return emcap_init(dev, Int32(input), Int32(norm)) == 0
    }

    func start() -> Bool {
        guard let dev else { return false }
        let me = Unmanaged.passUnretained(self).toOpaque()
        let frameCB: emcap_frame_cb = { ctx, data, _ in
            guard let ctx, let data else { return }
            Unmanaged<CaptureEngine>.fromOpaque(ctx).takeUnretainedValue().gotFrame(data)
        }
        let audioCB: emcap_audio_cb = { ctx, pcm, frames in
            guard let ctx, let pcm else { return }
            Unmanaged<CaptureEngine>.fromOpaque(ctx).takeUnretainedValue().gotAudio(pcm, Int(frames))
        }
        return emcap_start(dev, frameCB, audioCB, me) == 0
    }

    func close() {
        stopMonitor()
        let d = dev
        dev = nil
        if let d { emcap_close(d) }
    }

    /// Munka a vezérlő soron, időkorláttal. `done(true)` ha időben lefutott; `done(false)` ha beragadt:
    /// ekkor a régi sort (és az eszközkezelőt) elengedjük, és új sort kezdünk. A `done` a fő szálon fut.
    func ctl(_ name: String, timeout: Double = 8, _ work: @escaping () -> Void, done: ((Bool) -> Void)? = nil) {
        let q = ctlQ
        let gate = NSLock(); var finished = false
        func claim() -> Bool { gate.lock(); defer { gate.unlock() }; if finished { return false }; finished = true; return true }
        q.async {
            work()
            if claim() { DispatchQueue.main.async { done?(true) } }
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + timeout) { [weak self] in
            guard claim(), let self else { return }
            self.ctlGen += 1
            Log.write("HIBA: '\(name)' nem fejeződött be \(Int(timeout)) mp alatt – a beragadt USB-kezelőt elengedem, új vezérlő sor (#\(self.ctlGen))")
            self.ctlQ = DispatchQueue(label: "device-control-\(self.ctlGen)")
            self.dev = nil          // a beragadt szál még fogja; nem zárjuk be kétszer
            done?(false)
        }
    }

    /// A kép-réteg újraindítása (kijelző-ébredés után, vagy ha a réteg hibára futott).
    func flushPreview() {
        previewQ.async { self.displayLayer.flush() }
    }

    /// Képkocka-számláló a figyelőnek (bármely szálról).
    private let frameCountLock = NSLock()
    private var _frames: UInt64 = 0
    var framesSeen: UInt64 { frameCountLock.lock(); defer { frameCountLock.unlock() }; return _frames }

    /// Igaz, ha a kép egyszínű (a magnó kék képernyője, fekete, nincs jel). Csak olvasásra, a fő szálról.
    private(set) var pictureBlank = false
    private var blankCheckN = 0

    /// Minden 5. képkockán egy ritka rácson megnézi, egyszínű-e a kép (Y és szín szórása kicsi).
    private func checkBlank(_ data: UnsafePointer<UInt8>) {
        blankCheckN += 1
        guard blankCheckN % 5 == 0 else { return }
        var n = 0.0, sy = 0.0, syy = 0.0, su = 0.0, suu = 0.0, sv = 0.0, svv = 0.0
        let stride = Int(EMCAP_WIDTH) * 2
        var y = 40
        while y < 540 {
            var x = 40
            while x < 680 {
                let o = y * stride + (x & ~1) * 2
                let Y = Double(data[o]), U = Double(data[o + 1]), V = Double(data[o + 3])
                n += 1; sy += Y; syy += Y * Y; su += U; suu += U * U; sv += V; svv += V * V
                x += 20
            }
            y += 16
        }
        func sd(_ s: Double, _ ss: Double) -> Double { max(0, ss / n - (s / n) * (s / n)).squareRoot() }
        let blank = sd(sy, syy) < 6 && sd(su, suu) < 5 && sd(sv, svv) < 5
        DispatchQueue.main.async { self.pictureBlank = blank }
    }

    // USB szálon hívódik
    private func gotFrame(_ data: UnsafePointer<UInt8>) {
        frameCountLock.lock(); _frames &+= 1; frameCountLock.unlock()
        checkBlank(data)
        lock.lock()
        if previewBusy { lock.unlock(); return }
        previewBusy = true
        lock.unlock()

        var pbOut: CVPixelBuffer?
        if let pool { CVPixelBufferPoolCreatePixelBuffer(nil, pool, &pbOut) }
        guard let pb = pbOut else { lock.lock(); previewBusy = false; lock.unlock(); return }
        CVPixelBufferLockBaseAddress(pb, [])
        if let base = CVPixelBufferGetBaseAddress(pb) {
            emcap_preview_blend(data, base.assumingMemoryBound(to: UInt8.self), CVPixelBufferGetBytesPerRow(pb))
        }
        CVPixelBufferUnlockBaseAddress(pb, [])
        CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_601_4, .shouldPropagate)
        CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_EBU_3213, .shouldPropagate)
        CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, .shouldPropagate)

        previewQ.async { [weak self] in
            guard let self else { return }
            defer { self.lock.lock(); self.previewBusy = false; self.lock.unlock() }
            var fmt: CMVideoFormatDescription?
            CMVideoFormatDescriptionCreateForImageBuffer(allocator: nil, imageBuffer: pb, formatDescriptionOut: &fmt)
            guard let fmt else { return }
            var timing = CMSampleTimingInfo(duration: .invalid, presentationTimeStamp: CMClockGetTime(CMClockGetHostTimeClock()), decodeTimeStamp: .invalid)
            var sb: CMSampleBuffer?
            CMSampleBufferCreateReadyWithImageBuffer(allocator: nil, imageBuffer: pb, formatDescription: fmt, sampleTiming: &timing, sampleBufferOut: &sb)
            guard let sb else { return }
            if let arr = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: true), CFArrayGetCount(arr) > 0 {
                let dict = unsafeBitCast(CFArrayGetValueAtIndex(arr, 0), to: CFMutableDictionary.self)
                CFDictionarySetValue(dict, Unmanaged.passUnretained(kCMSampleAttachmentKey_DisplayImmediately).toOpaque(),
                                     Unmanaged.passUnretained(kCFBooleanTrue).toOpaque())
            }
            if self.displayLayer.status == .failed || self.displayLayer.requiresFlushToResumeDecoding { self.displayLayer.flush() }
            self.displayLayer.enqueue(sb)
        }
    }

    private func gotAudio(_ pcm: UnsafePointer<Int16>, _ frames: Int) {
        var l: Float = 0, r: Float = 0
        lock.lock()
        for i in 0..<frames {
            let a = Float(pcm[2 * i]) / 32768, b = Float(pcm[2 * i + 1]) / 32768
            l = max(l, abs(a)); r = max(r, abs(b))
            if monitorOn {
                if rCount >= ring.count { rHead = (rHead + 2) % ring.count; rCount -= 2 }
                let w = (rHead + rCount) % ring.count
                ring[w] = a; ring[(w + 1) % ring.count] = b
                rCount += 2
            }
        }
        peakL = max(peakL, l); peakR = max(peakR, r)
        lock.unlock()
    }

    /// Csúcsértékek az utolsó lekérdezés óta (0…1)
    func takePeaks() -> (Float, Float) {
        lock.lock(); defer { lock.unlock() }
        let p = (peakL, peakR); peakL = 0; peakR = 0
        return p
    }

    func startMonitor() {
        guard engine == nil else { return }
        let eng = AVAudioEngine()
        let fmt = AVAudioFormat(standardFormatWithSampleRate: 48000, channels: 2)!
        let src = AVAudioSourceNode(format: fmt) { [weak self] _, _, frameCount, abl -> OSStatus in
            guard let self else { return noErr }
            let bufs = UnsafeMutableAudioBufferListPointer(abl)
            let L = bufs[0].mData!.assumingMemoryBound(to: Float.self)
            let R = bufs.count > 1 ? bufs[1].mData!.assumingMemoryBound(to: Float.self) : L
            self.lock.lock()
            for i in 0..<Int(frameCount) {
                if self.rCount >= 2 {
                    L[i] = self.ring[self.rHead]; R[i] = self.ring[(self.rHead + 1) % self.ring.count]
                    self.rHead = (self.rHead + 2) % self.ring.count; self.rCount -= 2
                } else { L[i] = 0; R[i] = 0 }
            }
            self.lock.unlock()
            return noErr
        }
        eng.attach(src)
        eng.connect(src, to: eng.mainMixerNode, format: fmt)
        do {
            try eng.start()
            engine = eng
            lock.lock(); rHead = 0; rCount = 0; monitorOn = true; lock.unlock()
        } catch { onLog?("Hang monitor hiba: \(error.localizedDescription)") }
    }

    func stopMonitor() {
        lock.lock(); monitorOn = false; rCount = 0; lock.unlock()
        engine?.stop(); engine = nil
    }
}

// MARK: - Felvétel (ffmpeg)

final class Recorder {
    private var proc: Process?
    private var fifoPath: String?
    private var audioAttached = false
    private let stateLock = NSLock()
    private(set) var workURL: URL?
    private(set) var finalURL: URL?
    private var stderrTail = ""
    private(set) var preset: Preset = .h264p50

    func start(dev: OpaquePointer, ffmpeg: String, preset: Preset, folder: URL, name: String,
               maskBottom: Bool, cropEdges: Bool = false, withAudio: Bool) throws {
        self.preset = preset
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        // Fájlnév: az első felvétel pontosan a megadott név (pl. „02.mp4”); ha már van ilyen, a következők
        // <név>_02, <név>_03 … (a régi <név>_01 fájlokat és a félbemaradt .felvetel.mkv fájlokat is figyelembe veszi)
        let base = Tools.safeName(name)
        let existing = (try? FileManager.default.contentsOfDirectory(atPath: folder.path)) ?? []
        let fm = FileManager.default
        var used = 0   // a legnagyobb foglalt sorszám; a sima <név> az 1-es
        for f in existing {
            if f == base + ".mp4" || f == base + ".mkv" || f == base + ".felvetel.mkv" { used = max(used, 1); continue }
            guard f.hasPrefix(base + "_") else { continue }
            let rest = f.dropFirst(base.count + 1)
            let digits = rest.prefix(while: { $0.isASCII && $0.isNumber })
            if !digits.isEmpty, rest.dropFirst(digits.count).hasPrefix("."), let v = Int(digits) { used = max(used, v) }
        }
        func url(_ k: Int) -> URL {
            folder.appendingPathComponent(k <= 1 ? "\(base).\(preset.finalExt)" : "\(base)_\(String(format: "%02d", k)).\(preset.finalExt)")
        }
        var n = used + 1
        var fin = url(n)
        while fm.fileExists(atPath: fin.path) ||
              fm.fileExists(atPath: fin.deletingPathExtension().appendingPathExtension("felvetel.mkv").path) {
            n += 1; fin = url(n)
        }
        finalURL = fin
        // MKV-be veszünk (áramszünet/összeomlás esetén is visszanyerhető), a végén MP4-re csomagoljuk át
        let work = preset == .ffv1 ? fin : fin.deletingPathExtension().appendingPathExtension("felvetel.mkv")
        workURL = work

        var args = ["-hide_banner", "-nostats", "-loglevel", "error", "-y",
                    "-f", "rawvideo", "-pix_fmt", "yuyv422", "-video_size", "720x576", "-framerate", "25",
                    "-i", "pipe:0"]
        if withAudio {
            let fifo = NSTemporaryDirectory() + "szalagfelvevo_\(getpid())_\(Int(Date().timeIntervalSince1970)).pcm"
            unlink(fifo)
            if mkfifo(fifo, 0o600) != 0 { throw NSError(domain: "rec", code: 1, userInfo: [NSLocalizedDescriptionKey: "Nem sikerült a hang-csatornát létrehozni."]) }
            fifoPath = fifo
            args += ["-f", "s16le", "-ar", "48000", "-ac", "2", "-i", fifo]
        }

        var vf = ["setfield=tff"]
        if maskBottom { vf.append("drawbox=x=0:y=ih-10:w=iw:h=10:color=black:t=fill") }
        // Aktív képterület: x 9..708, y 2..575 (mérve); kicsit beljebb vágunk, a fejváltási sávot is levágva.
        let crop: [String] = (cropEdges && preset.canCrop) ? ["crop=694:558:12:6"] : []
        let back576: [String] = crop.isEmpty ? [] : ["scale=720:576:flags=lanczos"]
        let color = ["-color_primaries", "bt470bg", "-color_trc", "bt709", "-colorspace", "bt470bg", "-color_range", "tv"]
        switch preset {
        case .h264p50:
            vf += ["bwdif=mode=send_field:parity=tff:deint=all"] + crop + back576 + ["setsar=16/15", "format=yuv420p"]
            args += ["-vf", vf.joined(separator: ","), "-c:v", "libx264", "-preset", "medium", "-crf", "19",
                     "-maxrate", "9M", "-bufsize", "18M", "-g", "100", "-aspect", "4:3"] + color
        case .hd1080, .hd1080hevc, .hd720hevc:
            let (w, h) = preset == .hd720hevc ? (960, 720) : (1440, 1080)
            vf += ["bwdif=mode=send_field:parity=tff:deint=all"] + crop + ["hqdn3d=1.5:1.5:3:3",
                   "scale=\(w):\(h):flags=lanczos:in_color_matrix=bt601:out_color_matrix=bt709",
                   "unsharp=3:3:0.4:3:3:0", "setsar=1", "format=nv12"]
            args += ["-filter_threads", "4", "-vf", vf.joined(separator: ",")]
            if preset == .hd1080 {
                args += ["-c:v", "h264_videotoolbox", "-profile:v", "high", "-b:v", "6M", "-maxrate", "8M", "-bufsize", "12M"]
            } else if preset == .hd720hevc {
                // 720p: a 4 Mbit/s 1080p-vel arányos (~45 %), kb. 1,2 GB/óra
                args += ["-c:v", "hevc_videotoolbox", "-profile:v", "main", "-b:v", "2500k", "-maxrate", "4M", "-bufsize", "6M", "-tag:v", "hvc1"]
            } else {
                // fix 4 Mbit/s (mérve: SSIM ≈ 0,953, kb. 1,8 GB/óra; az állandó minőség zajos szalagon túl nagy fájlt adott)
                args += ["-c:v", "hevc_videotoolbox", "-profile:v", "main", "-b:v", "4M", "-maxrate", "6M", "-bufsize", "8M", "-tag:v", "hvc1"]
            }
            args += ["-g", "100", "-aspect", "4:3",
                     "-color_primaries", "bt709", "-color_trc", "bt709", "-colorspace", "bt709", "-color_range", "tv"]
        case .h265p50:
            vf += ["bwdif=mode=send_field:parity=tff:deint=all"] + crop + back576 + ["setsar=16/15", "format=yuv420p"]
            // Hardveres HEVC (Apple Silicon és 7. generációs Intel is tudja): gyors, a gyengébb gépeken is.
            args += ["-vf", vf.joined(separator: ","), "-c:v", "hevc_videotoolbox", "-profile:v", "main",
                     "-b:v", "2500k", "-maxrate", "4M", "-bufsize", "6M", "-g", "100",
                     "-tag:v", "hvc1", "-aspect", "4:3"] + color
        case .h264i:
            vf += ["scale=interl=1:flags=lanczos", "format=yuv420p", "setsar=16/15"]
            args += ["-vf", vf.joined(separator: ","), "-c:v", "libx264", "-preset", "medium", "-crf", "18",
                     "-maxrate", "10M", "-bufsize", "20M", "-g", "50", "-flags", "+ildct+ilme",
                     "-x264-params", "tff=1", "-field_order", "tt", "-aspect", "4:3"] + color
        case .ffv1:
            vf += ["setsar=16/15", "format=yuv422p"]
            args += ["-vf", vf.joined(separator: ","), "-c:v", "ffv1", "-level", "3", "-g", "1", "-slices", "16",
                     "-slicecrc", "1", "-field_order", "tt", "-aspect", "4:3"] + color
        }
        if withAudio {
            args += ["-map", "0:v", "-map", "1:a"]
            args += preset == .ffv1 ? ["-c:a", "pcm_s16le"] : ["-c:a", "aac", "-b:a", "256k"]
        } else {
            args += ["-map", "0:v"]
        }
        args.append(work.path)

        let p = Process()
        p.executableURL = URL(fileURLWithPath: ffmpeg)
        p.arguments = args
        let inPipe = Pipe(), errPipe = Pipe()
        p.standardInput = inPipe
        p.standardError = errPipe
        p.standardOutput = FileHandle.nullDevice
        errPipe.fileHandleForReading.readabilityHandler = { [weak self] h in
            let d = h.availableData
            guard !d.isEmpty, let s = String(data: d, encoding: .utf8) else { return }
            self?.stateLock.lock(); self?.stderrTail = String(((self?.stderrTail ?? "") + s).suffix(2000)); self?.stateLock.unlock()
            Log.write("ffmpeg: \(s.trimmingCharacters(in: .whitespacesAndNewlines).suffix(500))")
        }
        // A pipe-ok szülőoldali végei ne öröklődjenek a gyermekfolyamatba: különben az ffmpeg saját maga
        // tartja nyitva a bemenete író végét, és ha a program összeomlik, soha nem kap EOF-ot (árva ffmpeg).
        _ = fcntl(inPipe.fileHandleForWriting.fileDescriptor, F_SETFD, FD_CLOEXEC)
        _ = fcntl(errPipe.fileHandleForReading.fileDescriptor, F_SETFD, FD_CLOEXEC)
        try p.run()
        proc = p
        Log.write("Felvétel indul: \(work.path) formátum=\(preset.rawValue) hang=\(withAudio)")

        let vfd = fcntl(inPipe.fileHandleForWriting.fileDescriptor, F_DUPFD_CLOEXEC, 0)
        try? inPipe.fileHandleForWriting.close()
        guard emcap_record_start(dev, vfd, withAudio ? -2 : -1) == 0 else {
            p.terminate()
            throw NSError(domain: "rec", code: 2, userInfo: [NSLocalizedDescriptionKey: "A felvétel nem indult el."])
        }
        audioAttached = false
        if withAudio, let fifo = fifoPath {
            DispatchQueue.global().async { [weak self] in
                let fd = Darwin.open(fifo, O_WRONLY)       // vár, amíg az ffmpeg megnyitja
                guard let self else { if fd >= 0 { Darwin.close(fd) }; return }
                if fd >= 0 {
                    if emcap_record_attach_audio(dev, fd) == 0 {
                        self.stateLock.lock(); self.audioAttached = true; self.stateLock.unlock()
                    }
                }
            }
        }
    }

    var errorTail: String { stateLock.lock(); defer { stateLock.unlock() }; return stderrTail }
    var isAlive: Bool { proc?.isRunning ?? false }

    /// Folyamat megvárása időkorláttal; ha nem áll le: SIGINT (az ffmpeg ilyenkor még lezárja a fájlt),
    /// majd SIGTERM, végül SIGKILL. Igaz, ha magától, időben leállt.
    @discardableResult
    static func waitOrKill(_ p: Process, _ name: String, timeout: Double) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while p.isRunning && Date() < deadline { usleep(100_000) }
        if !p.isRunning { return true }
        Log.write("HIBA: \(name) nem állt le \(Int(timeout)) mp alatt – megszakítom (SIGINT)")
        p.interrupt()
        var t = Date().addingTimeInterval(8)
        while p.isRunning && Date() < t { usleep(100_000) }
        if p.isRunning { Log.write("\(name): SIGTERM"); p.terminate() }
        t = Date().addingTimeInterval(4)
        while p.isRunning && Date() < t { usleep(100_000) }
        if p.isRunning { Log.write("\(name): SIGKILL"); kill(p.processIdentifier, SIGKILL) }
        return false
    }

    private var remux: Process?
    private var aborted = false

    /// Leállítja a felvételt; a lezárás (és MP4 csomagolás) háttérben fut, a végén completion-t hív.
    /// Minden lépésnek időkorlátja van: beragadt ffmpeg nem tarthatja fogva a programot, a .mkv megmarad.
    func stop(dev: OpaquePointer, ffmpeg: String, progress: @escaping (String) -> Void,
              completion: @escaping (_ ok: Bool, _ message: String) -> Void) {
        let p = proc, fifo = fifoPath, work = workURL, fin = finalURL, preset = self.preset
        aborted = false
        Log.write("Felvétel leállítása: \(work?.lastPathComponent ?? "?")")
        DispatchQueue.global().async { [weak self] in
            guard let self else { return }
            self.stateLock.lock(); let attached = self.audioAttached; self.stateLock.unlock()
            if let fifo, !attached {
                // ha az ffmpeg még nem nyitotta meg, kiengedjük a várakozó open()-t
                let fd = Darwin.open(fifo, O_RDONLY | O_NONBLOCK); if fd >= 0 { Darwin.close(fd) }
            }
            // A sorok kiürítése külön szálon: ha az ffmpeg nem olvas, az író szálak blokkolnának.
            let recStopped = DispatchSemaphore(value: 0)
            DispatchQueue.global().async { emcap_record_stop(dev); recStopped.signal() }
            let queuesDrained = recStopped.wait(timeout: .now() + 20) == .success
            if !queuesDrained { Log.write("HIBA: a felvételi sorok nem ürültek ki 20 mp alatt (az ffmpeg nem olvas)") }
            if let p { Recorder.waitOrKill(p, "ffmpeg (kódoló)", timeout: queuesDrained ? 30 : 1) }
            if !queuesDrained { _ = recStopped.wait(timeout: .now() + 10) }
            if let fifo { unlink(fifo) }
            let status = p?.terminationStatus ?? -1
            let tail = self.errorTail
            Log.write("ffmpeg kilépett, kód: \(status)" + (tail.isEmpty ? "" : "; stderr vége: \(tail.suffix(600))"))
            guard let work, let fin else { completion(false, "Nincs kimeneti fájl."); return }
            if status != 0 && !FileManager.default.fileExists(atPath: work.path) {
                completion(false, "Az ffmpeg hibával állt le: \(tail)"); return
            }
            if preset == .ffv1 || self.aborted { completion(true, work.path); return }
            progress("MP4 lezárása…")
            // Rejtett ideiglenes néven zárunk le, és csak a kész fájlt nevezzük át .mp4-re: így egy mappát
            // figyelő feltöltő (pl. Google Drive) sosem kap félkész, közben még változó fájlt.
            let tmp = fin.deletingLastPathComponent().appendingPathComponent("." + fin.lastPathComponent + ".lezaras")
            try? FileManager.default.removeItem(at: tmp)
            let r = Process()
            r.executableURL = URL(fileURLWithPath: ffmpeg)
            r.arguments = ["-hide_banner", "-loglevel", "error", "-y", "-i", work.path, "-map", "0", "-c", "copy"]
                + (preset.isHEVC ? ["-tag:v", "hvc1"] : [])
                + ["-movflags", "+faststart", "-f", "mp4", tmp.path]
            r.standardOutput = FileHandle.nullDevice
            let rErr = Pipe(); r.standardError = rErr
            self.stateLock.lock(); self.remux = r; self.stateLock.unlock()
            var started = false
            do { try r.run(); started = true } catch { Log.write("HIBA: MP4 csomagolás nem indult: \(error)") }
            if started {
                // kb. 1 perc / 10 GB a valóságban; bőven hagyunk időt, de nem végtelent
                let size = ((try? FileManager.default.attributesOfItem(atPath: work.path)[.size]) as? NSNumber)?.doubleValue ?? 0
                // a faststart még egyszer átírja a fájlt: lassú lemezen 5 GB ~ több perc
                Recorder.waitOrKill(r, "ffmpeg (MP4 csomagolás)", timeout: max(300, size / 8_000_000))
            }
            self.stateLock.lock(); self.remux = nil; self.stateLock.unlock()
            if let errData = try? rErr.fileHandleForReading.readToEnd(), let e = String(data: errData, encoding: .utf8), !e.isEmpty {
                Log.write("MP4 csomagolás stderr: \(e.suffix(600))")
            }
            if started, r.terminationReason == .exit, r.terminationStatus == 0, !self.aborted,
               let a = try? FileManager.default.attributesOfItem(atPath: tmp.path),
               let sz = a[.size] as? NSNumber, sz.int64Value > 0,
               (try? FileManager.default.moveItem(at: tmp, to: fin)) != nil {
                try? FileManager.default.removeItem(at: work)
                Log.write("Mentve: \(fin.path) (\(sz.int64Value) bájt)")
                completion(true, fin.path)
            } else {
                // a félkész MP4 nem használható; a MKV megmarad, az is lejátszható
                try? FileManager.default.removeItem(at: tmp)
                Log.write("MP4 csomagolás nem sikerült / megszakítva – a MKV megmarad: \(work.path)")
                completion(true, work.path)
            }
        }
        proc = nil
    }

    /// Kilépéskor / eldobáskor: azonnal leállít minden ffmpeg folyamatot. A munkafájl (.mkv) a lemezen marad.
    func abortNow(dev: OpaquePointer?) {
        aborted = true
        stateLock.lock(); let r = remux; stateLock.unlock()
        if let r, r.isRunning { Log.write("MP4 csomagolás megszakítva (kilépés)"); kill(r.processIdentifier, SIGKILL) }
        if let p = proc, p.isRunning {
            Log.write("Kódoló megszakítva (kilépés)")
            p.interrupt()
            DispatchQueue.global().asyncAfter(deadline: .now() + 3) { if p.isRunning { kill(p.processIdentifier, SIGKILL) } }
        }
        if let dev { DispatchQueue.global().async { emcap_record_stop(dev) } }
        if let f = fifoPath { unlink(f) }
        proc = nil
    }
}

// MARK: - Modell

final class AppModel: ObservableObject {
    let engine = CaptureEngine()
    let recorder = Recorder()
    let updater = Updater()

    @Published var connected = false
    @Published var status = "Eszköz keresése…"
    @Published var signalOK = false
    @Published var levelL: Float = 0
    @Published var levelR: Float = 0
    @Published var hasAudio = false
    @Published var monitor = false { didSet { monitor ? engine.startMonitor() : engine.stopMonitor() } }

    @Published var input: Int = UserDefaults.standard.integer(forKey: "input") {
        didSet { UserDefaults.standard.set(input, forKey: "input"); applyInput() }
    }
    /// Színrendszer: 1 = PAL (alap), 2 = SECAM (régi magyar felvételek)
    @Published var colorSystem: Int = (UserDefaults.standard.integer(forKey: "colorsys") == 2) ? 2 : 1 {
        didSet { UserDefaults.standard.set(colorSystem, forKey: "colorsys"); applyNorm() }
    }
    @Published var preset: Preset = Preset(rawValue: UserDefaults.standard.string(forKey: "preset") ?? "") ?? Preset.standard {
        didSet { UserDefaults.standard.set(preset.rawValue, forKey: "preset") }
    }
    var previewCrop: Bool { cropEdges && preset.canCrop }
    @Published var cropEdges: Bool = UserDefaults.standard.object(forKey: "crop") as? Bool ?? true {
        didSet { UserDefaults.standard.set(cropEdges, forKey: "crop") }
    }
    @Published var maskBottom: Bool = UserDefaults.standard.object(forKey: "mask") as? Bool ?? true {
        didSet { UserDefaults.standard.set(maskBottom, forKey: "mask") }
    }
    @Published var folder: URL = {
        if let p = UserDefaults.standard.string(forKey: "folder") { return URL(fileURLWithPath: p) }
        return FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Movies/Szalagfelvételek")
    }() { didSet { UserDefaults.standard.set(folder.path, forKey: "folder") } }
    @Published var name = ""
    /// A munkaállomás neve vagy száma a bemondáshoz (pl. „2” → „Végzett a 2-es munkaállomás”).
    @Published var stationName: String = UserDefaults.standard.string(forKey: "station") ?? "" {
        didSet { UserDefaults.standard.set(stationName, forKey: "station") }
    }
    @Published var announceOn: Bool = UserDefaults.standard.object(forKey: "announce") as? Bool ?? true {
        didSet { UserDefaults.standard.set(announceOn, forKey: "announce") }
    }
    @Published var announceEnglish: Bool = UserDefaults.standard.bool(forKey: "announceEN") {
        didSet { UserDefaults.standard.set(announceEnglish, forKey: "announceEN") }
    }
    @Published var autoStopMinutes = UserDefaults.standard.integer(forKey: "autostop") {
        didSet { UserDefaults.standard.set(autoStopMinutes, forKey: "autostop") }
    }
    /// Leállítás, ha ennyi perce nincs kép (kék/fekete/nincs jel); 0 = soha. Alap: 10 perc
    /// (a szalagok közepén gyakran van 1 perc körüli kék szünet).
    @Published var noPictureStopMinutes: Int = UserDefaults.standard.object(forKey: "nopicture") as? Int ?? 10 {
        didSet { UserDefaults.standard.set(noPictureStopMinutes, forKey: "nopicture") }
    }

    @Published var recording = false
    @Published var finishing = false
    @Published var elapsed: Double = 0
    @Published var fileSize: Int64 = 0
    @Published var dropped: UInt64 = 0
    @Published var queuePeak: Int32 = 0
    @Published var freeSpace: Int64 = 0
    @Published var lastResult: String?
    @Published var lastResultOK = true
    @Published var ffmpegPath: String? = Tools.find("ffmpeg")

    private var timer: Timer?
    private var onFinished: (() -> Void)?
    private var activity: NSObjectProtocol?
    private var noSignalSince: Date?
    private var hadSignal = false
    /// A felvétel ideje (mp), amikor utoljára volt valódi kép – ez alapján ajánljuk fel a vég levágását.
    private var lastContentAt: Double = 0
    @Published var lastFile: URL?

    /// Amíg a program nyitva van, a Mac nem alhat el magától (a kijelző igen). Alvás után az USB
    /// képfolyam meghal – ez okozta, hogy a felvétel után a következő kazettánál nem volt kép.
    private var keepAwake: NSObjectProtocol?
    private var usr1: DispatchSourceSignal?
    private var usr2: DispatchSourceSignal?
    private var observers: [NSObjectProtocol] = []

    // figyelő (watchdog)
    private var lastFramesSeen: UInt64 = 0
    private var lastFrameAt = Date()
    private var pollBusy = false
    private var pollStuckSince: Date?
    @Published var reconnecting = false
    private var lastRecoverAt = Date.distantPast
    private var recoverFailures = 0
    private var lockLostAt: Date?
    private var lastLocked = false
    private var lastStatsLogAt = Date()
    private var lastStatsFrames: UInt64 = 0

    init() {
        Log.write("==== Szalagfelvevő \(Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "?") (\(Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "?")) indul; macOS \(ProcessInfo.processInfo.operatingSystemVersionString); ffmpeg: \(ffmpegPath ?? "nincs")")
        engine.onLog = { s in DispatchQueue.main.async { NSLog("%@", s) } }
        keepAwake = ProcessInfo.processInfo.beginActivity(options: [.idleSystemSleepDisabled],
                                                          reason: "Szalagfelvevő nyitva – az USB képfolyam alvás után megszakadna")
        let nc = NSWorkspace.shared.notificationCenter
        observers.append(nc.addObserver(forName: NSWorkspace.willSleepNotification, object: nil, queue: .main) { [weak self] _ in
            Log.write("A Mac elalszik (felvétel: \(self?.recording == true ? "igen" : "nem"))")
        })
        observers.append(nc.addObserver(forName: NSWorkspace.didWakeNotification, object: nil, queue: .main) { [weak self] _ in
            self?.systemDidWake()
        })
        observers.append(nc.addObserver(forName: NSWorkspace.screensDidWakeNotification, object: nil, queue: .main) { [weak self] _ in
            Log.write("Kijelző felébredt – előnézet frissítése")
            self?.engine.flushPreview()
        })
        // Teszt: `kill -USR1 <pid>` leállítja az USB képfolyamot (mintha alvás után meghalt volna) – a figyelőnek
        // 2 mp-en belül észre kell vennie és újra kell indítania.
        signal(SIGUSR1, SIG_IGN)
        let src = DispatchSource.makeSignalSource(signal: SIGUSR1, queue: .main)
        src.setEventHandler { [weak self] in
            guard let self, self.engine.dev != nil else { return }
            Log.write("TESZT: képfolyam leállítva (SIGUSR1)")
            let eng = self.engine
            eng.ctl("teszt leállítás", { if let d = eng.dev { emcap_stop(d) } })
        }
        src.resume(); usr1 = src
        // Teszt: `kill -USR2 <pid>` felvétel indítása/leállítása a ~/Movies/Szalagfelvevo_teszt mappába.
        signal(SIGUSR2, SIG_IGN)
        let src2 = DispatchSource.makeSignalSource(signal: SIGUSR2, queue: .main)
        src2.setEventHandler { [weak self] in
            guard let self else { return }
            if self.recording { Log.write("TESZT: felvétel leállítása (SIGUSR2)"); self.stopRecording() }
            else if !self.finishing {
                Log.write("TESZT: felvétel indítása (SIGUSR2)")
                self.startRecording(folderOverride: FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Movies/Szalagfelvevo_teszt"), nameOverride: "teszt")
            }
        }
        src2.resume(); usr2 = src2
        connect()
        let t = Timer(timeInterval: 0.1, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.tick() }
        }
        RunLoop.main.add(t, forMode: .common)   // modális ablak alatt is fusson a figyelő
        timer = t
        updater.isBusy = { [weak self] in guard let self else { return false }; return self.recording || self.finishing || self.quitting }
        updater.startAutomaticChecks()
    }

    private func systemDidWake() {
        Log.write("A Mac felébredt – az USB eszközt újraindítom")
        if recording {
            stopRecording(reason: "A Mac elaludt felvétel közben, ezért a felvételt lezártam. Az addig rögzített rész mentve.", problem: true) { [weak self] in
                self?.connect(reason: "ébredés alvásból")
            }
        } else if !finishing {
            connect(reason: "ébredés alvásból")
        }
    }

    /// Teljes újracsatlakozás: bezárás, megnyitás, (meleg) init, bemenet + AFE javítás, indítás.
    func connect(reason: String = "indítás") {
        guard !quitting else { Log.write("Csatlakozás kihagyva (kilépés folyamatban): \(reason)"); return }
        guard !recording else { Log.write("Újracsatlakozás kihagyva (felvétel fut): \(reason)"); return }
        Log.write("Csatlakozás (\(reason))…")
        status = "Eszköz keresése…"
        reconnecting = true
        connected = false
        let eng = engine
        let inp = input, norm = colorSystem
        var openErr: String?
        var ok = false, audio = false
        eng.ctl("csatlakozás", timeout: 25, {
            if eng.dev != nil { eng.close() }
            if let err = eng.open() { openErr = err; return }
            ok = eng.initDevice(input: inp, norm: norm) && eng.start()
            audio = eng.dev.map { emcap_has_audio($0) != 0 } ?? false
        }, done: { [weak self] inTime in
            guard let self else { return }
            self.reconnecting = false
            self.lastFrameAt = Date(); self.lastFramesSeen = self.engine.framesSeen
            self.pollBusy = false; self.pollStuckSince = nil
            if !inTime {
                self.connected = false
                self.status = "Az eszköz nem válaszol. Húzd ki és dugd vissza az USB-t, majd Újracsatlakozás."
            } else if let openErr {
                self.connected = false; self.status = openErr
                Log.write("Csatlakozás sikertelen: \(openErr)")
            } else {
                self.connected = ok
                self.hasAudio = audio
                self.status = ok ? "Csatlakoztatva" : "Az eszköz nem indult el. Húzd ki és dugd vissza, majd Újracsatlakozás."
                Log.write(ok ? "Csatlakoztatva (bemenet: \(inp == 1 ? "S-Video" : "kompozit"), \(norm == 2 ? "SECAM" : "PAL"), hang: \(audio))" : "Az eszköz nem indult el")
                if ok { self.engine.flushPreview() }
            }
        })
    }

    /// Csak a képfolyam újraindítása ugyanazon a kapcsolaton (emcap_stop/emcap_start + bemenet/AFE).
    /// Felvétel közben is használható: a felvételi sorok megmaradnak.
    private func restartStream(reason: String, fallbackToReconnect: Bool = true) {
        guard engine.dev != nil, !reconnecting, !quitting else { return }
        Log.write("Képfolyam újraindítása (\(reason))")
        reconnecting = true
        let eng = engine, inp = input
        var ok = false
        eng.ctl("képfolyam újraindítás", timeout: 10, {
            guard let d = eng.dev else { return }
            emcap_stop(d)
            var st = emcap_stats_t(); emcap_get_stats(d, &st)
            if st.dead != 0 { return }
            ok = eng.start()
            if ok { _ = emcap_set_input(d, Int32(inp)) }
        }, done: { [weak self] inTime in
            guard let self else { return }
            self.reconnecting = false
            self.lastFrameAt = Date(); self.lastFramesSeen = self.engine.framesSeen
            if inTime && ok {
                Log.write("Képfolyam újraindult")
                self.engine.flushPreview()
            } else {
                Log.write("Képfolyam újraindítás nem sikerült (időben: \(inTime))")
                if fallbackToReconnect { self.recoverHard(reason: "a képfolyam nem indult újra") }
            }
        })
    }

    /// Ha nincs kép az eszközről: felvétel közben előbb a képfolyamot indítjuk újra, ha az sem megy,
    /// lezárjuk a felvételt (mentve) és teljesen újracsatlakozunk.
    private func recover(reason: String, dead: Bool) {
        let backoff = [5.0, 10, 30, 60][min(recoverFailures, 3)]
        guard !quitting, !reconnecting, Date().timeIntervalSince(lastRecoverAt) > backoff else { return }
        lastRecoverAt = Date()
        recoverFailures += 1
        Log.write("Figyelő: \(reason) (\(recoverFailures). próbálkozás)")
        if recording && !dead {
            restartStream(reason: reason)
        } else {
            recoverHard(reason: reason)
        }
    }

    private func recoverHard(reason: String) {
        if recording {
            stopRecording(reason: "Megszakadt a kép az eszközről (\(reason)), ezért a felvételt lezártam. Az addig rögzített rész mentve.", problem: true) { [weak self] in
                self?.connect(reason: reason)
            }
        } else if !finishing {
            connect(reason: reason)
        }
    }

    func applyInput() {
        guard connected, !quitting, engine.dev != nil else { return }
        let i = input, eng = engine
        Log.write("Bemenet: \(i == 1 ? "S-Video" : "kompozit")")
        eng.ctl("bemenet váltás", { if let d = eng.dev { _ = emcap_set_input(d, Int32(i)) } })
    }

    func applyNorm() {
        guard connected, !quitting, engine.dev != nil else { return }
        let n = colorSystem, eng = engine
        Log.write("Színrendszer: \(n == 2 ? "SECAM" : "PAL")")
        eng.ctl("színrendszer váltás", { if let d = eng.dev { _ = emcap_set_norm(d, Int32(n)) } })
    }

    private var slowTick = 0
    func tick() {
        let (l, r) = engine.takePeaks()
        levelL = max(l, levelL * 0.85); levelR = max(r, levelR * 0.85)
        slowTick += 1
        guard slowTick % 10 == 0 else { return }
        let fm = FileManager.default
        freeSpace = Tools.freeBytes(fm.fileExists(atPath: folder.path) ? folder : folder.deletingLastPathComponent())
        if recording && freeSpace > 0 && freeSpace < 2_000_000_000 {
            stopRecording(reason: "Elfogyóban a hely a lemezen (2 GB alatt), ezért a felvételt leállítottam és lezártam.", problem: true)
        }
        watchdog()
        if engine.dev != nil, connected, !reconnecting, !quitting {
            guard !pollBusy else {
                // egy állapot-lekérdezés sem tarthat sokáig: ha beragad, az eszköz halott
                if let t = pollStuckSince, Date().timeIntervalSince(t) > 4 { recover(reason: "az eszköz nem válaszol", dead: true) }
                return
            }
            pollBusy = true; pollStuckSince = Date()
            var lk: Int32 = 0
            var st = emcap_stats_t()
            let eng = engine
            eng.ctl("állapot", timeout: 6, {
                guard let d = eng.dev else { return }
                var raw: Int32 = 0
                lk = emcap_signal_locked(d, &raw)
                emcap_get_stats(d, &st)
            }, done: { [weak self] inTime in
                guard let self else { return }
                self.pollBusy = false; self.pollStuckSince = nil
                if inTime { self.updateStatus(locked: lk == 1, st: st) }
                else { self.recover(reason: "állapot-lekérdezés beragadt", dead: true) }
            })
        }
    }

    /// Ha 2 mp-ig nem jön képkocka, vagy az eszköz halott, újraindítjuk a képfolyamot / újracsatlakozunk.
    private func watchdog() {
        let n = engine.framesSeen
        if n != lastFramesSeen { lastFramesSeen = n; lastFrameAt = Date(); if recoverFailures > 0 && Date().timeIntervalSince(lastRecoverAt) > 10 { recoverFailures = 0 } }
        guard connected, !reconnecting else { return }
        let gap = Date().timeIntervalSince(lastFrameAt)
        if gap > 2 {
            if status == "Csatlakoztatva" || status.hasPrefix("Nincs kép") { status = "Nincs kép az eszközről – újraindítás…" }
            recover(reason: String(format: "%.0f mp óta nem jön képkocka", gap), dead: false)
        } else if status.hasPrefix("Nincs kép") {
            status = "Csatlakoztatva"
        }
        if Date().timeIntervalSince(lastStatsLogAt) >= 60 {
            let fps = Double(n &- lastStatsFrames) / Date().timeIntervalSince(lastStatsLogAt)
            Log.write(String(format: "állapot: kép %.1f fps, jel %@, felvétel %@, kiesett %llu, ", fps, signalOK ? "OK" : "nincs",
                             recording ? Tools.hms(elapsed) : "nem", dropped) + "\(status)")
            lastStatsLogAt = Date(); lastStatsFrames = n
        }
    }

    private func updateStatus(locked: Bool, st: emcap_stats_t) {
        if st.dead != 0 { recover(reason: "az USB eszköz megszűnt / nem válaszol", dead: true) }
        if locked != lastLocked {
            Log.write(locked ? "Jel: van" : "Jel: elveszett")
            if locked, let t = lockLostAt, Date().timeIntervalSince(t) >= 2, !recording, !finishing {
                // kazettacsere után friss képfolyam (bemenet + AFE újra beállítva)
                restartStream(reason: "jel visszatért \(Int(Date().timeIntervalSince(t))) mp után", fallbackToReconnect: false)
            }
            lockLostAt = locked ? nil : Date()
            lastLocked = locked
        }
        signalOK = locked
        guard recording else { return }
        elapsed = Double(st.rec_video_frames) / 25.0
        dropped = st.rec_drop_frames
        queuePeak = st.rec_queue_peak
        if let w = recorder.workURL, let a = try? FileManager.default.attributesOfItem(atPath: w.path),
           let s = a[.size] as? NSNumber { fileSize = s.int64Value }
        if !recorder.isAlive {
            stopRecording(reason: "A kódoló váratlanul leállt: \(recorder.errorTail)", problem: true)
            return
        }
        let picture = locked && !engine.pictureBlank
        if picture { hadSignal = true; noSignalSince = nil; lastContentAt = elapsed }
        else if hadSignal && noSignalSince == nil { noSignalSince = Date() }
        if noPictureStopMinutes > 0, let t = noSignalSince, Date().timeIntervalSince(t) > Double(noPictureStopMinutes * 60) {
            stopRecording(reason: "\(noPictureStopMinutes) perce nincs kép (vége a szalagnak), a felvétel leállt.")
        } else if autoStopMinutes > 0 && elapsed >= Double(autoStopMinutes * 60) {
            stopRecording(reason: "Elérte a beállított időt (\(Tools.durationLabel(autoStopMinutes).replacingOccurrences(of: " után", with: ""))), a felvétel leállt.")
        }
    }

    var hoursLeft: Double { Double(freeSpace) / 1e9 / preset.gbPerHour }

    func startRecording(folderOverride: URL? = nil, nameOverride: String? = nil) {
        guard let d = engine.dev, let ff = ffmpegPath, !recording else { return }
        if freeSpace > 0 && hoursLeft < 1.5 {
            let a = NSAlert()
            a.messageText = "Kevés a szabad hely"
            a.informativeText = String(format: "Ebben a formátumban kb. %.1f órányi felvétel fér el. Ha elfogy a hely, a felvétel magától leáll és lezárul. Elindítod így is?", hoursLeft)
            a.addButton(withTitle: "Indítás"); a.addButton(withTitle: "Mégse")
            guard a.runModal() == .alertFirstButtonReturn else { return }
        }
        lastResult = nil
        do {
            try recorder.start(dev: d, ffmpeg: ff, preset: preset, folder: folderOverride ?? folder,
                               name: nameOverride ?? (name.isEmpty ? "Felvetel" : name), maskBottom: maskBottom, cropEdges: cropEdges, withAudio: hasAudio)
            recording = true
            elapsed = 0; fileSize = 0; dropped = 0
            hadSignal = signalOK; noSignalSince = nil; lastContentAt = 0; lastFile = nil
            activity = ProcessInfo.processInfo.beginActivity(options: [.idleSystemSleepDisabled, .userInitiated],
                                                             reason: "Szalag felvétele")
        } catch {
            lastResultOK = false
            lastResult = "Nem indult a felvétel: \(error.localizedDescription)"
        }
    }

    /// problem: hiba miatti leállás (bemondás: „hiba miatt leállt”). Kézi leállításnál nincs bemondás.
    func stopRecording(reason: String? = nil, problem: Bool = false, then: (() -> Void)? = nil) {
        guard recording, let d = engine.dev, let ff = ffmpegPath else { then?(); return }
        recording = false
        finishing = true
        status = "Felvétel lezárása…"
        Log.write("Felvétel leállítása" + (reason.map { ": \($0)" } ?? " (kézzel)") + String(format: " – hossz %@, kiesett %llu", Tools.hms(elapsed), dropped))
        recorder.stop(dev: d, ffmpeg: ff, progress: { s in DispatchQueue.main.async { self.status = s } }) { ok, msg in
            DispatchQueue.main.async {
                self.finishing = false
                self.status = self.connected ? "Csatlakoztatva" : self.status
                Log.write("Lezárás kész (\(ok ? "OK" : "HIBA")): \(msg)")
                if let a = self.activity { ProcessInfo.processInfo.endActivity(a); self.activity = nil }
                self.lastResultOK = ok
                let head = reason.map { $0 + "\n" } ?? ""
                self.lastResult = ok ? head + "Mentve: \(msg)" : head + msg
                let isProblem = problem || !ok
                if ok { NSSound(named: "Glass")?.play() } else { NSSound(named: "Basso")?.play() }
                if self.announceOn && (reason != nil || isProblem) {
                    Announcer.shared.announce(name: self.stationName, english: self.announceEnglish, problem: isProblem)
                }
                if ok, let f = self.recorder.finalURL {
                    self.lastFile = f
                    let tail = self.elapsed - self.lastContentAt
                    // az utolsó valódi kép után 3 mp-et meghagyunk, hogy a néző érezze: itt van vége a kazettának
                    if self.lastContentAt > 0 && tail > 6 { self.offerTailTrim(f, keep: self.lastContentAt + 3, tail: tail) }
                }
                then?()
                self.onFinished?(); self.onFinished = nil
            }
        }
    }

    /// Felajánlja a felvétel végén lévő kék/üres rész levágását (csak a legutolsó valódi kép utáni részt).
    /// Lap (sheet) az ablakon – nem tartja fogva az egész programot, a kilépés és a figyelő közben is működik.
    func offerTailTrim(_ f: URL, keep: Double, tail: Double) {
        let a = NSAlert()
        a.messageText = "A felvétel végén \(Tools.hms(tail)) kék/üres rész van."
        a.informativeText = "Levágjam? Csak a legutolsó valódi kép utáni részt vágom le, de utána még 3 másodpercet meghagyok, hogy érezhető legyen a vége. A szalag közbeni szünetekhez nem nyúlok."
        a.addButton(withTitle: "Levágás"); a.addButton(withTitle: "Megtartás")
        a.buttons.last?.keyEquivalent = "\u{1b}"
        guard let w = Self.mainWindow(excluding: trimWindow) else { Log.write("Végvágás: nincs ablak, kihagyva"); return }
        tailSheet = a
        a.beginSheetModal(for: w) { [weak self] resp in
            self?.tailSheet = nil
            Log.write("Végvágás ajánlat: \(resp == .alertFirstButtonReturn ? "levágás" : "megtartás")")
            if resp == .alertFirstButtonReturn { self?.trim(f, start: 0, end: keep) }
        }
    }
    private var tailSheet: NSAlert?
    func dismissSheets() {
        if let a = tailSheet, let w = a.window.sheetParent { w.endSheet(a.window, returnCode: .alertSecondButtonReturn) }
        tailSheet = nil
        trimWindow?.close(); trimWindow = nil
    }
    static func mainWindow(excluding: NSWindow? = nil) -> NSWindow? {
        NSApp.windows.first { $0 !== excluding && $0.isVisible && !($0 is NSPanel) && $0.sheetParent == nil && $0.canBecomeMain }
    }

    /// Vágás ffmpeg stream-másolással (újrakódolás nélkül, kulcskocka pontossággal), azonos néven.
    func trim(_ f: URL, start: Double, end: Double) {
        guard let ff = ffmpegPath else { return }
        status = "Vágás…"
        let tmp = f.deletingLastPathComponent().appendingPathComponent(".vagas_" + f.lastPathComponent)
        let hevc = recorder.preset.isHEVC
        var args = ["-hide_banner", "-loglevel", "error", "-y"]
        if start > 0.05 { args += ["-ss", String(format: "%.3f", start)] }
        args += ["-i", f.path, "-t", String(format: "%.3f", end - start), "-map", "0", "-c", "copy"]
        if f.pathExtension.lowercased() == "mp4" {
            args += ["-movflags", "+faststart"]
            if hevc { args += ["-tag:v", "hvc1"] }
        }
        args.append(tmp.path)
        DispatchQueue.global().async {
            let p = Process()
            p.executableURL = URL(fileURLWithPath: ff); p.arguments = args
            let err = Pipe(); p.standardError = err; p.standardOutput = FileHandle.nullDevice
            var ok = false
            do { try p.run(); p.waitUntilExit(); ok = p.terminationStatus == 0 } catch {}
            let msg = String(data: err.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
            if ok { ok = (try? FileManager.default.replaceItemAt(f, withItemAt: tmp)) != nil }
            if !ok { try? FileManager.default.removeItem(at: tmp) }
            DispatchQueue.main.async {
                self.status = "Csatlakoztatva"
                self.lastResultOK = ok
                self.lastResult = ok ? "Levágva. Mentve: \(f.path)" : "A vágás nem sikerült: \(msg)"
            }
        }
    }

    private var trimWindow: NSWindow?
    /// Kézi vágás: a felvétel megnyitása a macOS beépített vágó felületével.
    func manualTrim(_ f: URL) {
        let item = AVPlayerItem(url: f)
        let player = AVPlayer(playerItem: item)
        let pv = AVPlayerView(frame: NSRect(x: 0, y: 0, width: 800, height: 600))
        pv.player = player
        pv.controlsStyle = .floating
        let w = NSWindow(contentRect: pv.frame, styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        w.title = "Vágás – \(f.lastPathComponent)"
        w.contentView = pv
        w.isReleasedWhenClosed = false
        w.center(); w.makeKeyAndOrderFront(nil)
        trimWindow = w
        // a vágófelület csak betöltés után indítható
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.8) {
            guard pv.canBeginTrimming else {
                w.close(); self.trimWindow = nil
                self.lastResultOK = false; self.lastResult = "Ezt a fájlt a beépített vágó nem tudja megnyitni."
                return
            }
            pv.beginTrimming { result in
                let s0 = item.reversePlaybackEndTime, e0 = item.forwardPlaybackEndTime
                let dur = item.duration.seconds
                player.pause(); w.close(); self.trimWindow = nil
                guard result == .okButton else { return }
                let start = s0.isValid && !s0.isIndefinite ? s0.seconds : 0
                let end = e0.isValid && !e0.isIndefinite ? e0.seconds : dur
                guard end > start, start > 0.05 || end < dur - 0.05 else { return }
                self.trim(f, start: start, end: end)
            }
        }
    }

    func chooseFolder() {
        let p = NSOpenPanel()
        p.canChooseDirectories = true; p.canChooseFiles = false; p.canCreateDirectories = true
        p.directoryURL = folder
        p.prompt = "Kiválasztás"
        if p.runModal() == .OK, let u = p.url { folder = u }
    }

    /// Kilépés közbeni állapot
    var quitting = false

    /// Az eszköz bezárása időkorláttal – beragadt USB sem akadályozhatja a kilépést.
    func closeDevice(timeout: Double = 4, done: @escaping () -> Void) {
        let eng = engine
        if let o = keepAwake { ProcessInfo.processInfo.endActivity(o); keepAwake = nil }
        connected = false          // a tick() innentől nem kérdez le állapotot
        guard eng.dev != nil else { done(); return }
        eng.ctl("bezárás", timeout: timeout, { eng.close() }, done: { inTime in
            Log.write(inTime ? "Eszköz bezárva" : "Eszköz bezárása beragadt – kilépés enélkül")
            done()
        })
    }

    /// Felvétel leállítása, mentés, majd bezárás.
    func shutdownSaving(done: @escaping () -> Void) {
        quitting = true
        let closeAll = { [weak self] in self?.closeDevice(done: done) ?? done() }
        if recording { stopRecording(then: closeAll) }
        else if finishing { onFinished = closeAll }
        else { closeAll() }
    }

    /// Kilépés mentés nélkül: ffmpeg leállítva, a munkafájl (.mkv) a lemezen marad.
    func shutdownNow(discard: Bool, done: @escaping () -> Void) {
        quitting = true
        let work = recorder.workURL
        Log.write(discard ? "Kilépés: felvétel eldobva" : "Kilépés mentés nélkül (a .mkv megmarad)")
        // A felvétel leállítása is a vezérlő soron fut, a bezárás előtt (nem párhuzamosan vele).
        let eng = engine
        recorder.abortNow(dev: nil)
        eng.ctl("felvétel megszakítás", timeout: 4, { if let d = eng.dev { emcap_record_stop(d) } })
        recording = false
        if let a = activity { ProcessInfo.processInfo.endActivity(a); activity = nil }
        if discard, let work {
            // nem töröljük véglegesen: a Kukába kerül, onnan visszaállítható
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
                do { try FileManager.default.trashItem(at: work, resultingItemURL: nil); Log.write("Eldobott felvétel a Kukában: \(work.lastPathComponent)") }
                catch { Log.write("Eldobott felvétel nem került Kukába: \(error.localizedDescription)") }
                self.closeDevice(done: done)
            }
        } else {
            closeDevice(done: done)
        }
    }
}

// MARK: - Nézetek

final class PreviewNSView: NSView {
    let video: AVSampleBufferDisplayLayer
    var crop = false { didSet { if crop != oldValue { needsLayout = true } } }
    init(video: AVSampleBufferDisplayLayer) {
        self.video = video
        super.init(frame: .zero)
        let root = CALayer()
        root.backgroundColor = NSColor.black.cgColor
        root.masksToBounds = true
        layer = root
        wantsLayer = true
        root.addSublayer(video)
    }
    required init?(coder: NSCoder) { fatalError() }
    override func layout() {
        super.layout()
        CATransaction.begin(); CATransaction.setDisableActions(true)
        if crop {
            // ugyanaz a kivágás, mint a felvételen: 694×558 a (12,6) ponttól, 720×576-os képből
            let sx = bounds.width / 694, sy = bounds.height / 558
            video.frame = CGRect(x: -12 * sx, y: bounds.height - (576 - 6) * sy, width: 720 * sx, height: 576 * sy)
        } else {
            video.frame = bounds
        }
        CATransaction.commit()
    }
}

struct PreviewView: NSViewRepresentable {
    let layer: AVSampleBufferDisplayLayer
    var crop = false
    func makeNSView(context: Context) -> PreviewNSView { let v = PreviewNSView(video: layer); v.crop = crop; return v }
    func updateNSView(_ nsView: PreviewNSView, context: Context) { nsView.crop = crop; nsView.needsLayout = true }
}

struct LevelBar: View {
    let value: Float
    var body: some View {
        GeometryReader { g in
            ZStack(alignment: .leading) {
                RoundedRectangle(cornerRadius: 3).fill(Color.gray.opacity(0.25))
                RoundedRectangle(cornerRadius: 3)
                    .fill(value > 0.9 ? Color.red : (value > 0.6 ? Color.yellow : Color.green))
                    .frame(width: g.size.width * CGFloat(min(1, value)))
            }
        }
        .frame(height: 8)
    }
}

struct ContentView: View {
    @EnvironmentObject var m: AppModel

    var body: some View {
        HStack(alignment: .top, spacing: 16) {
            VStack(alignment: .leading, spacing: 8) {
                ZStack {
                    PreviewView(layer: m.engine.displayLayer, crop: m.previewCrop)
                    if m.reconnecting {
                        ProgressView("Újracsatlakozás…").progressViewStyle(.circular).foregroundColor(.white)
                            .padding(12).background(Color.black.opacity(0.6)).cornerRadius(8)
                    }
                    if !m.connected && !m.reconnecting {
                        VStack(spacing: 10) {
                            Image(systemName: "cable.connector").font(.system(size: 40))
                            Text(m.status).multilineTextAlignment(.center)
                            Button("Újracsatlakozás") { m.connect() }
                        }
                        .foregroundColor(.white).padding()
                    }
                    if m.recording {
                        VStack { HStack { Spacer()
                            Label("FELVÉTEL  \(Tools.hms(m.elapsed))", systemImage: "record.circle.fill")
                                .padding(6).background(Color.red.opacity(0.85)).foregroundColor(.white).cornerRadius(6)
                        }; Spacer() }.padding(10)
                    }
                }
                .aspectRatio(4.0 / 3.0, contentMode: .fit)
                .frame(minWidth: 640, minHeight: 480)
                .background(Color.black)
                .cornerRadius(6)

                HStack(spacing: 14) {
                    Label(m.signalOK ? "Jel: rendben" : "Jel: nincs", systemImage: m.signalOK ? "checkmark.circle.fill" : "exclamationmark.triangle.fill")
                        .foregroundColor(m.signalOK ? .green : .orange)
                    if m.hasAudio {
                        VStack(alignment: .leading, spacing: 3) {
                            HStack { Text("B").font(.caption2); LevelBar(value: m.levelL) }
                            HStack { Text("J").font(.caption2); LevelBar(value: m.levelR) }
                        }.frame(width: 180)
                        Toggle("Hang hallgatása", isOn: $m.monitor)
                    } else if m.connected {
                        Text("Hang nem érhető el ezen az eszközön").foregroundColor(.secondary)
                    }
                    Spacer()
                    Text(m.status).foregroundColor(.secondary).font(.caption)
                    Button { m.connect(reason: "kézi Újracsatlakozás gomb") } label: {
                        Label("Újracsatlakozás", systemImage: "arrow.clockwise")
                    }
                    .controlSize(.small)
                    .disabled(m.recording || m.finishing || m.reconnecting)
                    .help("Az USB eszköz újraindítása, ha nincs kép. Felvétel közben nem elérhető.")
                }
            }

            VStack(alignment: .leading, spacing: 14) {

                UpdateBanner(updater: m.updater)

                GroupBox("Bemenet") {
                  VStack(alignment: .leading, spacing: 8) {
                    Picker("", selection: $m.input) {
                        Text("Kompozit (sárga RCA)").tag(0)
                        Text("S-Video").tag(1)
                    }.pickerStyle(.radioGroup).labelsHidden().disabled(m.recording)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    HStack {
                        Text("Színrendszer")
                        Picker("Színrendszer", selection: $m.colorSystem) {
                            Text("PAL").tag(1)
                            Text("SECAM").tag(2)
                        }.pickerStyle(.segmented).labelsHidden().frame(width: 160)
                        Spacer()
                    }
                    .help("A legtöbb kazetta PAL. Ha a kép színei szivárványosak, soronként váltakozó színes csíkokkal, a felvétel SECAM (régi magyar tévéfelvételek): válts SECAM-ra.")
                    if m.colorSystem == 2 {
                        Text("SECAM bekapcsolva. Ha a következő kazettán furcsák a színek, válts vissza PAL-ra.")
                            .font(.caption).foregroundColor(.orange)
                    }
                  }
                }

                GroupBox("Mentés") {
                    VStack(alignment: .leading, spacing: 8) {
                        TextField("Ügyfél / kazetta neve", text: $m.name).disabled(m.recording)
                        HStack {
                            Text(m.folder.path).lineLimit(1).truncationMode(.middle).font(.caption)
                            Spacer()
                            Button("Mappa…") { m.chooseFolder() }.disabled(m.recording)
                        }
                        Text("Formátum (felbontás · tömörítés)").font(.caption).foregroundColor(.secondary)
                        Picker("Formátum", selection: $m.preset) {
                            ForEach(Preset.allCases) { p in
                                Text(p.title).tag(p)
                                if p == .h265p50 || p == .h264p50 { Divider() }
                            }
                        }.labelsHidden().disabled(m.recording)
                        .frame(maxWidth: .infinity)
                        Text("\(m.preset.size). \(m.preset.help) (\(m.preset.estimate))").font(.caption).foregroundColor(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                        Toggle("Fejváltási zaj elfedése a kép alján", isOn: $m.maskBottom).disabled(m.recording)
                        Toggle("Fekete szélek levágása", isOn: $m.cropEdges).disabled(m.recording || !m.preset.canCrop)
                        if !m.preset.canCrop {
                            Text("Archív formátumnál a kép érintetlen marad (csak a sávok vannak kitakarva).")
                                .font(.caption).foregroundColor(.secondary)
                        }
                        Picker("Automatikus leállítás", selection: $m.autoStopMinutes) {
                            Text("Nincs").tag(0)
                            ForEach([30, 60, 90, 120, 180, 240, 300, 360], id: \.self) { Text(Tools.durationLabel($0)).tag($0) }
                        }
                        Picker("Leállítás, ha nincs kép", selection: $m.noPictureStopMinutes) {
                            Text("Soha").tag(0)
                            ForEach([5, 10, 15, 20], id: \.self) { Text($0 == 10 ? "10 perc (alap)" : "\($0) perc").tag($0) }
                        }.help("Kék vagy fekete kép, illetve jel nélkül ennyi perc után leáll. A szalag közbeni rövid kék szünetek nem állítják le.")
                        Text("Szabad hely: \(Tools.gb(m.freeSpace)) (kb. \(String(format: "%.0f", m.hoursLeft)) óra)")
                            .font(.caption)
                            .foregroundColor(m.hoursLeft < 1 ? .red : (m.hoursLeft < 3 ? .orange : .secondary))
                    }.frame(maxWidth: .infinity, alignment: .leading)
                }

                GroupBox {
                    DisclosureGroup {
                        VStack(alignment: .leading, spacing: 8) {
                            TextField("Munkaállomás száma vagy neve (pl. 2)", text: $m.stationName)
                            Toggle("Hangos bemondás a felvétel végén", isOn: $m.announceOn)
                            Picker("Nyelv", selection: $m.announceEnglish) {
                                Text("Magyar").tag(false)
                                Text("English").tag(true)
                            }.pickerStyle(.segmented).disabled(!m.announceOn)
                            HStack {
                                Button("Próba") {
                                    Announcer.shared.announce(name: m.stationName, english: m.announceEnglish, problem: false, repeats: 1)
                                }.disabled(!m.announceOn)
                                Text("„\(Announcer.text(name: m.stationName, english: m.announceEnglish || !Announcer.hasHungarian, problem: false))”")
                                    .font(.caption).foregroundColor(.secondary).lineLimit(1)
                            }
                            if !m.announceEnglish && !Announcer.hasHungarian {
                                Text("Ezen a gépen nincs magyar beszédhang, ezért angolul mondja be. Magyar hang: Rendszerbeállítások → Kisegítő lehetőségek → Felolvasott tartalom → Rendszerhang → Hangok kezelése → Magyar.")
                                    .font(.caption).foregroundColor(.orange).fixedSize(horizontal: false, vertical: true)
                            }
                            Text("Ha a felvétel a szalag végén vagy a beállított időnél áll le, bemondja, hogy végzett. Hiba miatti leállásnál is szól. Kézi leállításnál nem.")
                                .font(.caption).foregroundColor(.secondary).fixedSize(horizontal: false, vertical: true)
                        }.padding(.top, 4)
                    } label: {
                        Label(m.stationName.isEmpty ? "Értesítés (munkaállomás neve)" : "Értesítés: \(Announcer.label(m.stationName))",
                              systemImage: m.announceOn ? "speaker.wave.2" : "speaker.slash")
                    }
                }

                if m.ffmpegPath == nil {
                    Text("Hiányzik az ffmpeg. Telepítés: Terminálban  brew install ffmpeg").foregroundColor(.red).font(.caption)
                }

                if m.recording {
                    VStack(alignment: .leading, spacing: 4) {
                        Text("Idő: \(Tools.hms(m.elapsed))").font(.title3.monospacedDigit())
                        Text("Fájlméret: \(Tools.gb(m.fileSize))").monospacedDigit()
                        if m.dropped > 0 { Text("Kiesett képkockák: \(m.dropped)").foregroundColor(.orange) }
                    }
                    Button(role: .destructive) { m.stopRecording() } label: {
                        Label("Felvétel leállítása", systemImage: "stop.fill").frame(maxWidth: .infinity)
                    }.controlSize(.large)
                } else {
                    Button { m.startRecording() } label: {
                        Label(m.finishing ? "Lezárás…" : "Felvétel indítása", systemImage: "record.circle").frame(maxWidth: .infinity)
                    }
                    .controlSize(.large).buttonStyle(.borderedProminent).tint(.red)
                    .disabled(!m.connected || m.finishing || m.ffmpegPath == nil)
                }

                if let r = m.lastResult {
                    HStack(alignment: .top) {
                        Image(systemName: m.lastResultOK ? "checkmark.seal.fill" : "xmark.octagon.fill")
                            .foregroundColor(m.lastResultOK ? .green : .red)
                        Text(r).font(.caption).textSelection(.enabled).fixedSize(horizontal: false, vertical: true)
                    }
                    if m.lastResultOK, let path = r.components(separatedBy: "Mentve: ").last, r.contains("Mentve: ") {
                        HStack {
                            Button("Megmutatás a Finderben") { NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: path)]) }
                            if path.lowercased().hasSuffix(".mp4") {
                                Button("Vágás…") { m.manualTrim(URL(fileURLWithPath: path)) }.disabled(m.recording || m.finishing)
                            }
                        }
                    }
                }
                Spacer()
            }
            .frame(width: 330)
        }
        .padding(16)
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    var model: AppModel?
    private var replied = false
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    /// A kilépés soha nem szakad meg csendben: üresjáratban azonnal kilép; felvétel közben megkérdezi,
    /// lezárás közben választható a „Kilépés mentés nélkül”. Minden úton van végső időkorlát.
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard let model else { return .terminateNow }
        if model.quitting { return .terminateLater }   // már folyamatban (pl. második Cmd-Q)
        Log.write("Kilépés kérve (felvétel: \(model.recording), lezárás: \(model.finishing))")
        model.dismissSheets()
        if model.recording {
            let a = NSAlert()
            a.messageText = "Felvétel folyamatban"
            a.informativeText = "Mi legyen a mostani felvétellel?"
            a.addButton(withTitle: "Leállítod és elmented")
            a.addButton(withTitle: "Eldobod")
            a.addButton(withTitle: "Mégse")
            a.buttons[1].hasDestructiveAction = true
            a.buttons[2].keyEquivalent = "\u{1b}"
            switch a.runModal() {
            case .alertFirstButtonReturn:
                model.status = "Felvétel lezárása, utána kilépek…"
                model.shutdownSaving { self.finish() }
                armDeadline(seconds: 600)
                return .terminateLater
            case .alertSecondButtonReturn:
                model.shutdownNow(discard: true) { self.finish() }
                armDeadline(seconds: 15)
                return .terminateLater
            default:
                Log.write("Kilépés megszakítva (Mégse)")
                return .terminateCancel
            }
        }
        if model.finishing {
            let a = NSAlert()
            a.messageText = "A felvétel lezárása folyamatban"
            a.informativeText = "Néhány másodperc, utána a program magától kilép. Ha most lépsz ki, a lezáratlan .mkv fájl megmarad a mappában (az is lejátszható)."
            a.addButton(withTitle: "Megvárom, utána kilépek")
            a.addButton(withTitle: "Kilépés mentés nélkül")
            a.addButton(withTitle: "Mégse")
            a.buttons[2].keyEquivalent = "\u{1b}"
            switch a.runModal() {
            case .alertFirstButtonReturn:
                model.shutdownSaving { self.finish() }
                armDeadline(seconds: 600)
                return .terminateLater
            case .alertSecondButtonReturn:
                model.shutdownNow(discard: false) { self.finish() }
                armDeadline(seconds: 10)
                return .terminateLater
            default:
                return .terminateCancel
            }
        }
        model.quitting = true
        model.closeDevice { self.finish() }
        armDeadline(seconds: 6)
        return .terminateLater
    }

    private func finish() {
        guard !replied else { return }
        replied = true
        Log.write("Kilépés")
        Log.flush()
        NSApp.reply(toApplicationShouldTerminate: true)
    }

    private func armDeadline(seconds: Double) {
        DispatchQueue.main.asyncAfter(deadline: .now() + seconds) { [weak self] in
            guard let self, !self.replied else { return }
            Log.write("HIBA: a kilépés \(Int(seconds)) mp alatt sem fejeződött be – kilépés mindenképp")
            self.model?.recorder.abortNow(dev: nil)
            self.finish()
        }
    }
}

@main
struct SzalagfelvevoApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) var delegate
    @StateObject private var model = AppModel()
    var body: some Scene {
        WindowGroup("Szalagfelvevő") {
            ContentView().environmentObject(model)
                .onAppear { delegate.model = model }
                .navigationTitle(model.stationName.trimmingCharacters(in: .whitespaces).isEmpty ? "Szalagfelvevő" : "Szalagfelvevő – \(Announcer.label(model.stationName))")
        }
        .windowResizability(.contentMinSize)
        .commands {
            CommandGroup(after: .appInfo) {
                Button("Frissítések keresése…") { model.updater.check(manual: true) }
            }
        }
    }
}
