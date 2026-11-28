// world - PackBits 风格字节流 RLE 实现（S4）。
#include "FactorySave/Core/RleCodec.h"

#include <algorithm>

namespace World::Save
{

namespace
{

void SetError(std::string* OutError, const char* Message)
{
    if (OutError != nullptr)
    {
        *OutError = Message;
    }
}

} // namespace

std::vector<std::uint8_t> RleCodec::Encode(std::span<const std::uint8_t> Input)
{
    std::vector<std::uint8_t> Output;
    Output.reserve(Input.size() + Input.size() / 128 + 1);

    const std::size_t Size = Input.size();
    std::size_t Index = 0;
    while (Index < Size)
    {
        // 先看当前位置能形成多长的重复串（最多 130）。
        std::size_t Run = 1;
        while (Index + Run < Size && Input[Index + Run] == Input[Index] && Run < RleMaxRepeat)
        {
            ++Run;
        }

        if (Run >= RleMinRepeat)
        {
            Output.push_back(static_cast<std::uint8_t>(
                0x80u | static_cast<std::uint8_t>(Run - RleMinRepeat)));
            Output.push_back(Input[Index]);
            Index += Run;
            continue;
        }

        // 否则收集一段字面量，直到出现 3 连重复或达到 128 字节。
        const std::size_t LiteralStart = Index;
        std::size_t LiteralCount = 0;
        while (Index < Size && LiteralCount < RleMaxLiteral)
        {
            if (Index + 2 < Size && Input[Index] == Input[Index + 1] &&
                Input[Index] == Input[Index + 2])
            {
                break;
            }
            ++Index;
            ++LiteralCount;
        }

        // 进入分支时 LiteralCount 至少为 1：若为 0 说明当前位置就是 3 连重复，
        // 上面的 Run >= 3 分支已经处理掉了。
        Output.push_back(static_cast<std::uint8_t>(LiteralCount - 1));
        Output.insert(Output.end(), Input.begin() + static_cast<std::ptrdiff_t>(LiteralStart),
                      Input.begin() + static_cast<std::ptrdiff_t>(Index));
    }

    return Output;
}

bool RleCodec::Decode(std::span<const std::uint8_t> Encoded,
                      std::size_t ExpectedSize,
                      std::vector<std::uint8_t>& Out,
                      std::string* OutError)
{
    std::vector<std::uint8_t> Result;
    // 不按 ExpectedSize 直接 reserve，避免坏头诱导超大分配；按实际增长。
    Result.reserve(std::min<std::size_t>(ExpectedSize, 64u * 1024u));

    std::size_t Index = 0;
    while (Index < Encoded.size())
    {
        const std::uint8_t Control = Encoded[Index++];
        if ((Control & 0x80u) == 0u)
        {
            const std::size_t Count = static_cast<std::size_t>(Control) + 1u;
            if (Encoded.size() - Index < Count)
            {
                SetError(OutError, "rle literal run exceeds input");
                return false;
            }
            if (Result.size() > ExpectedSize || Count > ExpectedSize - Result.size())
            {
                SetError(OutError, "rle output exceeds expected size");
                return false;
            }
            Result.insert(Result.end(), Encoded.begin() + static_cast<std::ptrdiff_t>(Index),
                          Encoded.begin() + static_cast<std::ptrdiff_t>(Index + Count));
            Index += Count;
        }
        else
        {
            const std::size_t Count = static_cast<std::size_t>(Control & 0x7Fu) + RleMinRepeat;
            if (Index >= Encoded.size())
            {
                SetError(OutError, "rle repeat run misses its byte");
                return false;
            }
            if (Result.size() > ExpectedSize || Count > ExpectedSize - Result.size())
            {
                SetError(OutError, "rle output exceeds expected size");
                return false;
            }
            Result.insert(Result.end(), Count, Encoded[Index]);
            ++Index;
        }
    }

    if (Result.size() != ExpectedSize)
    {
        SetError(OutError, "rle output size mismatch");
        return false;
    }

    Out = std::move(Result);
    return true;
}

} // namespace World::Save
