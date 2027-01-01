#pragma once

namespace Smokes::Game {

class Dx11LogoOverlay {
public:
    [[nodiscard]] bool Install(float DisplaySeconds = 5.0f) noexcept;
    void Uninstall() noexcept;

private:
    bool m_Installed = false;
};

} // namespace Smokes::Game
