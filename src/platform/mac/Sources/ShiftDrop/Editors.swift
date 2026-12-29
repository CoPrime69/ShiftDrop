import AppKit

/// The slices that open an editor or ask something before they run, and where each answer goes: the photo editor,
/// the video and audio editor, or a small prompt (Normalize's loudness, Split's parts...). A recipe of your own with
/// "ask": false runs straight away with its own params, as on Windows.
enum Editors {
    static func wantsInput(_ recipe: Recipe) -> Bool {
        guard let step = recipe.steps.first, (step.params["ask"] as? Bool) != false else { return false }
        return PhotoEditor.handles(step.action) || MediaEditor.handles(step.action) || MediaTools.options(for: step.action) != nil
    }

    /// `run` gets the recipe with the choices in its params, and the files; nothing happens when it is cancelled.
    static func open(_ recipe: Recipe, files: [URL], run: @escaping (Recipe, [URL]) -> Void) {
        guard let step = recipe.steps.first else { return }
        if PhotoEditor.handles(step.action) {
            PhotoEditor.open(recipe: recipe, files: files, done: run)
        } else if MediaEditor.handles(step.action) {
            MediaEditor.open(recipe: recipe, files: files, done: run)
        } else if let ask = MediaTools.options(for: step.action) {
            let title = recipe.detail.components(separatedBy: ":").first ?? recipe.label   // "Normalize Volume"
            guard let values = EditorPrompt.ask(title: title, message: ask.message, options: ask.options) else { return }
            var r = recipe
            r.steps[0].params.merge(values) { _, chosen in chosen }
            r.steps[0].params["ask"] = false
            run(r, files)
        }
    }
}
