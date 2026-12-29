import Vision
import CoreGraphics

/// Text recognition with the Vision framework (replaces Windows.Media.Ocr). Runs on the Neural Engine / GPU, offline.
enum OCR {
    static func text(in image: CGImage) throws -> String {
        let request = VNRecognizeTextRequest()
        request.recognitionLevel = .accurate
        request.usesLanguageCorrection = true
        let language = Prefs.ocrLanguage   // Settings › Text recognition language; "" reads any
        if language.isEmpty || !languages.contains(language) {
            request.automaticallyDetectsLanguage = true
        } else {
            request.recognitionLanguages = [language]
        }
        try VNImageRequestHandler(cgImage: image, options: [:]).perform([request])
        let lines = (request.results ?? []).sorted {   // top to bottom, then left to right
            abs($0.boundingBox.midY - $1.boundingBox.midY) > 0.01 ? $0.boundingBox.midY > $1.boundingBox.midY : $0.boundingBox.minX < $1.boundingBox.minX
        }
        return lines.compactMap { $0.topCandidates(1).first?.string }.joined(separator: "\n")
    }
}
