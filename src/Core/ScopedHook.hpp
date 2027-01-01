#pragma once

#include <MinHook.h>

namespace Smokes::Core {

class ScopedHook {
public:
    ScopedHook() noexcept = default;
    ~ScopedHook() noexcept { Reset(); }

    ScopedHook(const ScopedHook&) = delete;
    ScopedHook& operator=(const ScopedHook&) = delete;

    ScopedHook(ScopedHook&& Other) noexcept
        : m_Target(Other.m_Target), m_Original(Other.m_Original), m_Active(Other.m_Active) {
        Other.m_Target = nullptr;
        Other.m_Original = nullptr;
        Other.m_Active = false;
    }

    ScopedHook& operator=(ScopedHook&& Other) noexcept {
        if (this != &Other) {
            Reset();
            m_Target = Other.m_Target;
            m_Original = Other.m_Original;
            m_Active = Other.m_Active;
            Other.m_Target = nullptr;
            Other.m_Original = nullptr;
            Other.m_Active = false;
        }
        return *this;
    }

    [[nodiscard]] bool Install(void* Target, void* Detour) noexcept {
        Reset();
        if (Target == nullptr || Detour == nullptr) {
            return false;
        }
        if (MH_CreateHook(Target, Detour, &m_Original) != MH_OK) {
            return false;
        }
        if (MH_EnableHook(Target) != MH_OK) {
            MH_RemoveHook(Target);
            m_Original = nullptr;
            return false;
        }
        m_Target = Target;
        m_Active = true;
        return true;
    }

    void Reset() noexcept {
        if (m_Active && m_Target != nullptr) {
            MH_DisableHook(m_Target);
            MH_RemoveHook(m_Target);
        }
        m_Target = nullptr;
        m_Original = nullptr;
        m_Active = false;
    }

    template <typename Fn>
    [[nodiscard]] Fn GetOriginal() const noexcept {
        return reinterpret_cast<Fn>(m_Original);
    }

    [[nodiscard]] bool IsActive() const noexcept { return m_Active; }

private:
    void* m_Target = nullptr;
    void* m_Original = nullptr;
    bool m_Active = false;
};

} // namespace Smokes::Core
