#include "apps/desktop/windows_output_choice.hpp"
#include <array>
#include <cstdio>
#include <string_view>

int main() {
    namespace pick=desktop::windowsOutput;
    using namespace std::literals;
    const std::array catalog{"Speaker"sv,"Headset"sv,"Headset (2)"sv};
    const std::array colliding{"Speaker"sv,"Headset"sv,"Headset (2)"sv,"Headset (2)"sv,""sv};
    if (pick::uniqueRow(catalog,"Speaker"sv)!=0 || pick::uniqueRow(catalog,"Headset (2)"sv)!=2 ||
        pick::uniqueRow(catalog,"Removed"sv)>=0 || pick::uniqueRow(colliding,""sv)>=0 ||
        pick::uniqueRow(colliding,"Headset (2)"sv)>=0 || pick::uniqueRow(colliding,"Headset"sv)!=1)
        return 1;
    if (!pick::noInputMatch(catalog,""sv) || pick::noInputMatch(colliding,""sv))
        return 3;
    if (!pick::confirmed(1,1,true,false) || pick::confirmed(1,0,true,false) ||
        pick::confirmed(1,-1,true,false) || pick::confirmed(-1,-1,true,false) ||
        pick::confirmed(1,1,false,false) || pick::confirmed(1,1,true,true))
        return 2;
    std::puts("PASS selected output row: unique labels, exact resolved row, vanished and invalidated routes plus blank capture lookup rejected");
}
