#pragma once
#include <QByteArrayView>
#include <array>
#include <cstring>

namespace powercommscada::project {
// Freeze a possibly output-aliased view before clearing any caller-owned
// result. The key stays in a fixed-size local buffer and is wiped on every exit.
class FrozenPackageKey final {
public:
    explicit FrozenPackageKey(QByteArrayView key) noexcept : m_valid(key.size()==32) {
        if(m_valid)std::memcpy(m_bytes.data(),key.data(),m_bytes.size());
    }
    ~FrozenPackageKey(){volatile char *bytes=m_bytes.data();for(std::size_t i=0;i<m_bytes.size();++i)bytes[i]=0;}
    FrozenPackageKey(const FrozenPackageKey&)=delete;
    FrozenPackageKey&operator=(const FrozenPackageKey&)=delete;
    bool valid()const noexcept{return m_valid;}
    QByteArrayView view()const noexcept{return {m_bytes.data(),m_valid?qsizetype(32):qsizetype(0)};}
private:
    std::array<char,32> m_bytes{};
    bool m_valid;
};
} // namespace powercommscada::project
