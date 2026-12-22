#pragma once

#include <stdexcept>
#include <string>

enum class InstanceErrorCode {
    NotBound,
    ProviderExpired,
    ProviderTypeMismatch,
    WrongThread
};

class InstanceError : public std::runtime_error
{
public:
    InstanceError(InstanceErrorCode code, const std::string &message)
        : std::runtime_error(message), m_code(code) {}

    InstanceErrorCode code() const noexcept { return m_code; }

private:
    InstanceErrorCode m_code;
};
