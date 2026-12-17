#ifndef ML_LETTEREDITOR_H
#define ML_LETTEREDITOR_H

#include <Model/Mime.h>
#include <Model/Rich.h>
#include <CZ/AK/Nodes/AKCoreTextEditor.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ML
{

/// The text of a message being written, with its styles and pictures.
class LetterEditor final : public CZ::AKCoreTextEditor
{
public:
    explicit LetterEditor(CZ::AKNode *parent = nullptr) noexcept;

    /// @p files: where its pictures are.
    void load(const Rich &rich, const std::vector<Attachment> &files) noexcept;
    Rich written() const noexcept { return fromKay(richText()); }

    /// Shows a picture where the caret is, @p width px wide (0: as it is). False if it isn't one that can be shown.
    bool insert(const Attachment &picture, int width = 0) noexcept;
    using AKCoreTextEditor::insert;

    /// As HTML and as plain text.
    bool copy(const CZ::CZInputEvent &e) noexcept override;
    void paste() noexcept override { paste(false); }

    /// @p plain: with the style of the text around it.
    void paste(bool plain) noexcept;

    /// A picture was pasted ("image/png" and its contents).
    std::function<void(const std::string &type, const std::string &data)> onPicture;

protected:
    void keyboardKeyEvent(const CZ::CZKeyboardKeyEvent &e) override;

private:
    CZ::AKRichText toKay(const Rich &rich) const noexcept;
    Rich fromKay(const CZ::AKRichText &text) const noexcept;
    void learn(const Attachment &picture) noexcept;
    static std::shared_ptr<const CZ::AKTextPicture> sized(const std::shared_ptr<const CZ::AKTextPicture> &picture, int width) noexcept;

    std::map<std::string, std::shared_ptr<const CZ::AKTextPicture>> m_pictures; // By Content-ID
};

}

#endif // ML_LETTEREDITOR_H
