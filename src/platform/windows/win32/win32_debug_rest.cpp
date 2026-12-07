#include <winsock2.h>
#include <ws2tcpip.h>
#include "platform/windows/win32/win32_debug_rest.hpp"
#include "platform/windows/directx11/directx11_bootstrap.hpp"
#include "platform/windows/directx11/directx11_back_buffer_capture.hpp"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace helengine::windows {
namespace {
enum class Pending { None, Pointer, Frame };
/// All session data belongs to the primary render thread.
struct Session {
    SOCKET listener = INVALID_SOCKET, client = INVALID_SOCKET;
    std::string token, request, response, bitmap;
    size_t sent = 0;
    ULONGLONG deadline = 0;
    uint64_t frame = 0;
    int width = 0, height = 0, x = 0, y = 0;
    bool ownsPointer = false, down = false, consumed = false, hdr = false;
    Pending pending = Pending::None;
    ~Session() {
        if (client != INVALID_SOCKET) closesocket(client);
        if (listener != INVALID_SOCKET) { closesocket(listener); WSACleanup(); }
    }
} session;
/// Closes a finished or stalled connection and discards outstanding response data.
void CloseClient() {
    closesocket(session.client); session.client = INVALID_SOCKET;
    session.request.clear(); session.response.clear(); session.bitmap.clear();
    session.pending = Pending::None; session.sent = 0;
}
/// Queues a length-delimited response for nonblocking transmission.
void Reply(const char* status, const char* mime, std::string body) {
    session.response = std::string("HTTP/1.1 ") + status + "\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Type: " + mime
        + "\r\nX-HelEngine-Frame: " + std::to_string(session.frame) + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    session.response += body;
    session.pending = Pending::None;
}
/// Returns dimensions and the last successfully presented frame.
std::string State() {
    return "{\"frame\":" + std::to_string(session.frame) + ",\"width\":" + std::to_string(session.width)
        + ",\"height\":" + std::to_string(session.height) + ",\"hdr\":" + (session.hdr ? "true" : "false") + "}";
}
/// Parses one unsigned decimal coordinate or port with no trailing characters.
bool Number(std::string_view value, int& result) {
    auto parsed = std::from_chars(value.data(), value.data()+value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data()+value.size() && result >= 0;
}
/// Dispatches only complete requests with the session bearer; pointer requests have no body.
void Dispatch() {
    const auto end = session.request.find("\r\n\r\n");
    const std::string headers = session.request.substr(0,end+2);
    std::istringstream fields(headers);
    std::string field;
    std::getline(fields, field); // skip the request line
    bool authenticated = false;
    while (std::getline(fields, field)) {
        auto separator = field.find(':');
        if (separator == std::string::npos || _stricmp(field.substr(0,separator).c_str(),"Authorization") != 0) continue;
        auto value = field.substr(separator+1);
        auto first = value.find_first_not_of(" \t"), last = value.find_last_not_of(" \t\r");
        authenticated = first != std::string::npos && last != std::string::npos && value.substr(first,last-first+1) == "Bearer " + session.token;
        break;
    }
    if (!authenticated) {
        Reply("401 Unauthorized","text/plain","session bearer required"); return;
    }
    std::istringstream line(headers.substr(0,headers.find("\r\n")));
    std::string method,path,version;
    line >> method >> path >> version;
    if (method=="GET" && path=="/state") { Reply("200 OK","application/json",State()); return; }
    if (method=="GET" && path=="/frame") { session.pending=Pending::Frame; return; }
    const std::string prefix="/pointer?action=";
    if (method!="POST" || path.rfind(prefix,0)!=0) { Reply("404 Not Found","text/plain","unknown route"); return; }
    auto px=path.find("&x=",prefix.size()), py=path.find("&y=",px);
    int x,y;
    if (px==std::string::npos || py==std::string::npos || !Number(path.substr(px+3,py-px-3),x) ||
        !Number(path.substr(py+3),y) || x>=session.width || y>=session.height) {
        Reply("400 Bad Request","text/plain","invalid client coordinates"); return;
    }
    auto action=path.substr(prefix.size(),px-prefix.size());
    if (action!="down" && action!="up" && action!="move") { Reply("400 Bad Request","text/plain","invalid action"); return; }
    if ((action=="down" && session.down) || (action=="up" && !session.down)) { Reply("409 Conflict","text/plain","invalid button transition"); return; }
    session.ownsPointer=true; session.x=x; session.y=y;
    if (action!="move") session.down=action=="down";
    session.consumed=false; session.pending=Pending::Pointer;
}
}
void Win32DebugRest::Start() {
    const char* portText=std::getenv("HELENGINE_DEBUG_REST_PORT");
    if (!portText) return;
    const char* bearer=std::getenv("HELENGINE_DEBUG_REST_TOKEN");
    int port;
    if (!Number(portText,port) || port==0 || port>65535 || !bearer || strlen(bearer)<32 || strlen(bearer)>128)
        throw std::runtime_error("Invalid debug REST port or token (32 to 128 characters required).");
    session.token=bearer;
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2,2),&data)) throw std::runtime_error("Debug REST Winsock initialization failed.");
    session.listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    sockaddr_in address{}; address.sin_family=AF_INET; address.sin_port=htons(static_cast<u_short>(port)); address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    u_long mode=1; BOOL exclusive=TRUE;
    if (session.listener==INVALID_SOCKET || setsockopt(session.listener,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof(exclusive)) ||
        ioctlsocket(session.listener,FIONBIO,&mode) || bind(session.listener,reinterpret_cast<sockaddr*>(&address),sizeof(address)) || listen(session.listener,4))
        throw std::runtime_error("Debug REST loopback listener could not start.");
}
void Win32DebugRest::Tick(int width,int height,bool hdr) {
    if (session.listener==INVALID_SOCKET) return;
    session.width=width; session.height=height; session.hdr=hdr;
    if (session.client==INVALID_SOCKET) {
        session.client=accept(session.listener,nullptr,nullptr);
        if (session.client==INVALID_SOCKET) return;
        session.deadline=GetTickCount64()+10000;
    }
    if (GetTickCount64()>session.deadline) { CloseClient(); return; }
    if (!session.response.empty()) {
        int n=send(session.client,session.response.data()+session.sent,static_cast<int>((std::min)(session.response.size()-session.sent,size_t(262144))),0);
        if (n>0) { session.sent+=n; session.deadline=GetTickCount64()+10000; }
        if (session.sent==session.response.size() || (n==SOCKET_ERROR && WSAGetLastError()!=WSAEWOULDBLOCK)) CloseClient();
        return;
    }
    if (session.pending!=Pending::None) return;
    char buffer[2048];
    int n=recv(session.client,buffer,sizeof(buffer),0);
    if (n<=0) { if (n==0 || WSAGetLastError()!=WSAEWOULDBLOCK) CloseClient(); return; }
    session.request.append(buffer,n);
    if (session.request.size()>8192) Reply("431 Request Header Fields Too Large","text/plain","header limit");
    else if (session.request.find("\r\n\r\n")!=std::string::npos) Dispatch();
}
bool Win32DebugRest::Pointer(int& x,int& y,bool& down) {
    if (!session.ownsPointer) return false;
    x=session.x; y=session.y; down=session.down; session.consumed=true; return true;
}
void Win32DebugRest::BeforePresent(DirectX11Bootstrap& output) {
    if (session.pending!=Pending::Frame) return;
    try {
        int w,h;
        auto pixels=DirectX11BackBufferCapture(output).ReadBgra(w,h);
        BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{};
        file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(info); file.bfSize=file.bfOffBits+static_cast<DWORD>(pixels.size());
        info.biSize=sizeof(info); info.biWidth=w; info.biHeight=-h; info.biPlanes=1; info.biBitCount=32; info.biCompression=BI_RGB;
        session.bitmap.assign(reinterpret_cast<const char*>(&file),sizeof(file)); session.bitmap.append(reinterpret_cast<const char*>(&info),sizeof(info));
        session.bitmap.append(reinterpret_cast<const char*>(pixels.data()),pixels.size());
    } catch (const std::exception& e) { Reply("500 Capture Failed","text/plain",e.what()); }
}
void Win32DebugRest::Presented(bool success) {
    if (session.listener==INVALID_SOCKET) return;
    if (!success) { if (session.pending!=Pending::None) Reply("503 Not Presented","text/plain","presentation unavailable"); return; }
    ++session.frame;
    if (session.pending==Pending::Frame && !session.bitmap.empty()) Reply("200 OK","image/bmp",std::move(session.bitmap));
    else if (session.pending==Pending::Pointer && session.consumed) Reply("200 OK","application/json",State());
}
}
