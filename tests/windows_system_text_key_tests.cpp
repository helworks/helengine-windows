#include "platform/windows/services/win32_system_text_key.hpp"
#include <iostream>
#include <stdexcept>
using helengine::windows::Win32SystemTextKey;
/// Rejects identity collisions which would silently reuse the wrong rendered text.
void Require(bool value){if(!value)throw std::runtime_error("Text layout cache identity collision.");}
/// Exercises every request field, exact subpixel changes, embedded separators and stable repeat requests.
int main(){try{
    const auto base=Win32SystemTextKey::Create("a|b",2,0,false,17,1,120,false,0,true,1,2,100,40);
    Require(base==Win32SystemTextKey::Create("a|b",2,0,false,17,1,120,false,0,true,1,2,100,40));
    for(int field=0;field<14;field++){
        const auto changed=Win32SystemTextKey::Create(field==0?"a|c":"a|b",field==1?3:2,field==2?1:0,field==3,
            field==4?17.00001f:17,field==5?1.00001f:1,field==6?121:120,field==7,field==8?1:0,field!=9,
            field==10?1.00001f:1,field==11?2.00001f:2,field==12?100.0001f:100,field==13?40.0001f:40);
        Require(base!=changed);
    }
    Require(base!=Win32SystemTextKey::Create(std::string("a|b\0extra",9),2,0,false,17,1,120,false,0,true,1,2,100,40));
    std::cout<<"Text layout cache identity: repeat, 14 field changes and embedded null passed.\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
