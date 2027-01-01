#pragma once

#include "Game/TrialController.hpp"

namespace Smokes::Game {

class SmokeEventListener {
public:
    explicit SmokeEventListener(TrialController* Controller) noexcept : m_Controller(Controller) {}

    void OnSmokeDetonateEvent(float X, float Y, float Z) noexcept {
        if (m_Controller != nullptr) {
            m_Controller->OnSmokeDetonated(Vec3{X, Y, Z});
        }
    }

private:
    TrialController* m_Controller = nullptr;
};

} // namespace Smokes::Game
