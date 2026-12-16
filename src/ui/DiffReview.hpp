#pragma once

#include "ui/Widgets.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

class wxWindow;

namespace git_tools {

struct DiffLineRef {
    std::wstring path;
    bool         oldSide = false;
    int          line    = 0;
    std::wstring text;
};

struct DiffNote {
    std::wstring              key;
    std::wstring              path;
    bool                      oldSide = false;
    int                       line    = 0;
    std::vector<std::wstring> lines;
};

class DiffReview {
public:
    virtual ~DiffReview() = default;

    virtual void Attach(wxWindow* window, std::function<void()> changed) = 0;
    virtual void Detach()                                                = 0;

    [[nodiscard]] virtual std::vector<DiffNote> Notes() const = 0;
    [[nodiscard]] virtual std::wstring          Status() const { return {}; }
    [[nodiscard]] virtual MenuEntries Entries(const std::optional<DiffLineRef>& line,
                                              const std::wstring&               note) = 0;
};

}
