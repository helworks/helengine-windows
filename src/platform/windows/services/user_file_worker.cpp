#include "user_file_worker.hpp"
#include "windows_file_handle.hpp"
#include "windows_sha256.hpp"
#include "windows_mutex_lock.hpp"
#include "windows_staged_file.hpp"
#include <objbase.h>
#include <winternl.h>
#include <algorithm>
#include <array>
#include <cwctype>
#include <stdexcept>

namespace helengine::windows {
namespace {
/// Creates a failure whose data containers remain empty.
UserFileResult Failure(UserFileNativeError error,const std::string& message) {UserFileResult result;result.Error=error;result.Message=message;return result;}
/// Preserves portable failure categories and the Win32 numeric diagnostic.
UserFileResult SystemFailure(DWORD code) {
    auto error=UserFileNativeError::IoError;
    if(code==ERROR_FILE_NOT_FOUND||code==ERROR_PATH_NOT_FOUND) error=UserFileNativeError::NotFound;
    else if(code==ERROR_ACCESS_DENIED||code==ERROR_PRIVILEGE_NOT_HELD) error=UserFileNativeError::AccessDenied;
    else if(code==ERROR_SHARING_VIOLATION||code==ERROR_LOCK_VIOLATION) error=UserFileNativeError::Busy;
    else if(code==ERROR_CANT_ACCESS_FILE||code==ERROR_REPARSE_TAG_INVALID||code==ERROR_REPARSE_TAG_MISMATCH) error=UserFileNativeError::SymbolicLink;
    return Failure(error,"Win32 user-file operation failed ("+std::to_string(code)+").");
}
/// Requires valid UTF-8 and preserves each Unicode scalar without platform name normalization.
bool Wide(const std::string& value,std::wstring& result) {
    if(value.empty()){result.clear();return true;}
    const int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
    if(count<=0)return false;result.resize(count);return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count)==count;
}
/// Encodes a directory name and rejects invalid UTF-16 instead of publishing lossy metadata.
bool Utf8(const wchar_t* value,int count,std::string& result) {
    const int length=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,count,nullptr,0,nullptr,nullptr);
    if(length<=0)return false;result.resize(length);return WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,count,result.data(),length,nullptr,nullptr)==length;
}
/// Excludes traversal, streams, device aliases, trailing-dot normalization and all Windows forbidden name characters.
bool ValidPath(const std::string& path,bool listing) {
    if(path.empty())return listing;
    if(path.size()>32760||path.front()=='/'||path.find_first_of("\\:*?\"<>|")!=std::string::npos)return false;
    std::wstring checked;if(!Wide(path,checked))return false;
    size_t start=0;
    for(;;){const size_t end=path.find('/',start);const auto part=path.substr(start,end==std::string::npos?end:end-start);
        if(part.empty()||part=="."||part==".."||part.back()=='.'||part.back()==' '||part.size()>255)return false;
        for(unsigned char c:part)if(c<32)return false;
        auto stem=part.substr(0,part.find('.'));for(char& c:stem)if(c>='a'&&c<='z')c-=32;
        if(stem=="CON"||stem=="PRN"||stem=="AUX"||stem=="NUL"||stem=="CONIN$"||stem=="CONOUT$"||(stem.size()==4&&(stem.substr(0,3)=="COM"||stem.substr(0,3)=="LPT")&&stem[3]>='0'&&stem[3]<='9'))return false;
        if(end==std::string::npos)return true;start=end+1;}
}
/// Opens one component relative to a pinned directory; kernel no-reparse traversal avoids check/use symlink races.
WindowsFileHandle OpenChild(HANDLE parent,const std::wstring& name,bool directory,ACCESS_MASK access,ULONG share,ULONG disposition,UserFileResult& error) {
    using Create=NTSTATUS(NTAPI*)(PHANDLE,ACCESS_MASK,POBJECT_ATTRIBUTES,PIO_STATUS_BLOCK,PLARGE_INTEGER,ULONG,ULONG,ULONG,ULONG,PVOID,ULONG);
    using Convert=ULONG(NTAPI*)(NTSTATUS);
    static const auto create=reinterpret_cast<Create>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtCreateFile"));
    static const auto convert=reinterpret_cast<Convert>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlNtStatusToDosError"));
    if(!create||!convert){error=Failure(UserFileNativeError::Unavailable,"Root-relative Windows file APIs are unavailable.");return WindowsFileHandle();}
    UNICODE_STRING unicode{};unicode.Buffer=const_cast<PWSTR>(name.data());unicode.Length=static_cast<USHORT>(name.size()*sizeof(wchar_t));unicode.MaximumLength=unicode.Length;
    OBJECT_ATTRIBUTES attributes{};attributes.Length=sizeof(attributes);attributes.RootDirectory=parent;attributes.ObjectName=&unicode;attributes.Attributes=0x40|0x1000;
    IO_STATUS_BLOCK io{};HANDLE value=INVALID_HANDLE_VALUE;
    const NTSTATUS status=create(&value,access|SYNCHRONIZE|FILE_READ_ATTRIBUTES,&attributes,&io,nullptr,FILE_ATTRIBUTE_NORMAL,share,disposition,0x20|0x200000|(directory?1:0x40),nullptr,0);
    if(status<0){error=static_cast<ULONG>(status)==0xC000050B?Failure(UserFileNativeError::SymbolicLink,"Reparse points cannot be traversed."):SystemFailure(convert(status));std::string diagnostic;Utf8(name.data(),static_cast<int>(name.size()),diagnostic);error.Message+=" Component="+diagnostic+" native status="+std::to_string(static_cast<ULONG>(status))+" access="+std::to_string(access)+".";return WindowsFileHandle();}
    WindowsFileHandle result(value);FILE_ATTRIBUTE_TAG_INFO tag{};
    if(!GetFileInformationByHandleEx(value,FileAttributeTagInfo,&tag,sizeof(tag))){error=SystemFailure(GetLastError());return WindowsFileHandle();}
    if(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT){error=Failure(UserFileNativeError::SymbolicLink,"Reparse points cannot be traversed.");return WindowsFileHandle();}
    return result;
}
/// Pins every root ancestor against rename; this service deliberately never resolves personal Documents implicitly.
HANDLE OpenRoot(const std::string& path,std::vector<WindowsFileHandle>& pins,UserFileResult& error,bool writing=false) {
    std::wstring root;if(!Wide(path,root)){error=Failure(UserFileNativeError::InvalidPath,"Root is not valid UTF-8.");return INVALID_HANDLE_VALUE;}
    std::replace(root.begin(),root.end(),L'/',L'\\');
    size_t position=0;std::wstring anchor;
    if(root.size()>=3&&root[1]==L':'&&root[2]==L'\\'&&std::iswalpha(root[0])){anchor=root.substr(0,3);position=3;}
    else if(root.rfind(L"\\\\",0)==0&&root.rfind(L"\\\\?",0)!=0&&root.rfind(L"\\\\.",0)!=0){const auto server=root.find(L'\\',2),share=server==std::wstring::npos?server:root.find(L'\\',server+1);if(server!=std::wstring::npos&&server>2){anchor=share==std::wstring::npos?root+L"\\":root.substr(0,share+1);position=share==std::wstring::npos?root.size():share+1;}}
    if(anchor.empty()){error=Failure(UserFileNativeError::InvalidPath,"Root must be an absolute drive or UNC directory.");return INVALID_HANDLE_VALUE;}
    WindowsFileHandle first(CreateFileW(anchor.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES|FILE_TRAVERSE|SYNCHRONIZE|((writing&&position>=root.size())?FILE_ADD_FILE:0),FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!first.Valid()){error=SystemFailure(GetLastError());return INVALID_HANDLE_VALUE;}
    FILE_ATTRIBUTE_TAG_INFO tag{};if(!GetFileInformationByHandleEx(first.Get(),FileAttributeTagInfo,&tag,sizeof(tag))){error=SystemFailure(GetLastError());return INVALID_HANDLE_VALUE;}
    if(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT){error=Failure(UserFileNativeError::SymbolicLink,"Root anchor is a reparse point.");return INVALID_HANDLE_VALUE;}
    pins.push_back(std::move(first));
    while(position<root.size()) {const auto end=root.find(L'\\',position);const auto part=root.substr(position,end==std::wstring::npos?end:end-position);std::string check;if(!Utf8(part.data(),static_cast<int>(part.size()),check)||!ValidPath(check,false)){error=Failure(UserFileNativeError::InvalidPath,"Root contains a noncanonical path component.");return INVALID_HANDLE_VALUE;}
        auto next=OpenChild(pins.back().Get(),part,true,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES|FILE_TRAVERSE|((writing&&(end==std::wstring::npos||end+1==root.size()))?FILE_ADD_FILE:0),FILE_SHARE_READ|FILE_SHARE_WRITE,1,error);if(!next.Valid())return INVALID_HANDLE_VALUE;pins.push_back(std::move(next));if(end==std::wstring::npos)break;position=end+1;}
    return pins.back().Get();
}
/// Traverses root-relative directories while keeping every opened ancestor pinned for the operation.
WindowsFileHandle OpenRelative(HANDLE root,const std::string& path,bool directory,std::vector<WindowsFileHandle>& pins,UserFileResult& error,ULONG finalShare=FILE_SHARE_READ,ACCESS_MASK finalAccess=0) {
    HANDLE current=root;size_t start=0;
    if(path.empty()){HANDLE copy=INVALID_HANDLE_VALUE;if(!DuplicateHandle(GetCurrentProcess(),root,GetCurrentProcess(),&copy,0,FALSE,DUPLICATE_SAME_ACCESS))error=SystemFailure(GetLastError());return WindowsFileHandle(copy);}
    for(;;){const auto end=path.find('/',start);std::wstring component;Wide(path.substr(start,end==std::string::npos?end:end-start),component);const bool final=end==std::string::npos;
        auto next=OpenChild(current,component,!final||directory,(final&&finalAccess)?finalAccess:(!final||directory)?FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES|FILE_TRAVERSE:GENERIC_READ,final?finalShare:FILE_SHARE_READ|FILE_SHARE_WRITE,1,error);
        if(!next.Valid())return WindowsFileHandle();if(final)return next;pins.push_back(std::move(next));current=pins.back().Get();start=end+1;}
}
/// Enumerates from the pinned directory handle, returning all entries or one explicit bound failure.
UserFileResult ListDirectory(HANDLE directory,const std::string& path,int maximumEntries,const UserFileRequest& request) {
    UserFileResult result;std::array<uint8_t,65536> buffer{};bool first=true;
    for(;;){if(request.IsCanceled())return {};const auto kind=first?FileIdBothDirectoryRestartInfo:FileIdBothDirectoryInfo;first=false;
        if(!GetFileInformationByHandleEx(directory,kind,buffer.data(),static_cast<DWORD>(buffer.size()))){const DWORD code=GetLastError();if(code==ERROR_NO_MORE_FILES)break;return SystemFailure(code);}
        size_t offset=0;
        for(;;){const auto* item=reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer.data()+offset);std::string name;
            if(!Utf8(item->FileName,static_cast<int>(item->FileNameLength/2),name))return Failure(UserFileNativeError::InvalidPath,"Directory contains invalid Unicode.");
            if(name!="."&&name!=".."){if(result.Entries.size()>=static_cast<size_t>(maximumEntries))return Failure(UserFileNativeError::TooManyEntries,"Directory exceeds the requested entry limit.");UserFileNativeEntry value;value.Name=name;value.RelativePath=path.empty()?name:path+"/"+name;value.Kind=(item->FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)?UserFileNativeKind::SymbolicLink:(item->FileAttributes&FILE_ATTRIBUTE_DIRECTORY)?UserFileNativeKind::Directory:UserFileNativeKind::File;value.SizeBytes=item->EndOfFile.QuadPart;value.ModificationTimeUnixMilliseconds=item->LastWriteTime.QuadPart/10000-11644473600000LL;result.Entries.push_back(std::move(value));}
            if(!item->NextEntryOffset)break;offset+=item->NextEntryOffset;}
    }
    std::sort(result.Entries.begin(),result.Entries.end(),[](const auto& a,const auto& b){return a.Name<b.Name;});return result;
}
/// Reads one extra byte to detect growth beyond the explicit caller bound.
UserFileResult ReadContents(HANDLE file,int maximumBytes,const UserFileRequest& request) {
    UserFileResult result;result.Bytes.resize(static_cast<size_t>(maximumBytes)+1);size_t offset=0;
    while(offset<result.Bytes.size()){if(request.IsCanceled())return {};DWORD count=0;if(!ReadFile(file,result.Bytes.data()+offset,static_cast<DWORD>(std::min<size_t>(65536,result.Bytes.size()-offset)),&count,nullptr))return SystemFailure(GetLastError());if(!count)break;offset+=count;}
    if(offset>static_cast<size_t>(maximumBytes))return Failure(UserFileNativeError::TooLarge,"File exceeds the requested byte limit.");result.Bytes.resize(offset);return result;
}
/// Accepts only the canonical lowercase wire identity representation.
bool ValidSha256(const std::string& value){return value.size()==64&&std::all_of(value.begin(),value.end(),[](char c){return(c>='0'&&c<='9')||(c>='a'&&c<='f');});}
/// Hashes a retained payload with the same identity algorithm used by file preconditions.
std::string PayloadDigest(const std::vector<uint8_t>& bytes){WindowsSha256 hash;hash.Add(bytes.data(),bytes.size());return hash.Finish();}
/// Hashes a pinned regular file without retaining its complete bytes, checking cancellation between chunks.
UserFileResult FileIdentity(HANDLE file,int64_t expectedLength,int maximumBytes,const UserFileRequest& request) {
    LARGE_INTEGER size{},zero{};if(!GetFileSizeEx(file,&size)||!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN))return SystemFailure(GetLastError());
    if(size.QuadPart>maximumBytes)return Failure(UserFileNativeError::TooLarge,"Existing file exceeds platform bounds.");
    if(expectedLength>=0&&size.QuadPart!=expectedLength)return Failure(UserFileNativeError::Conflict,"Referenced file length changed.");
    WindowsSha256 hash;std::array<uint8_t,65536> buffer{};int64_t total=0;
    for(;;){if(request.IsCanceled())return Failure(UserFileNativeError::Canceled,"Publication canceled before commit.");DWORD count=0;if(!ReadFile(file,buffer.data(),static_cast<DWORD>(buffer.size()),&count,nullptr))return SystemFailure(GetLastError());if(!count)break;total+=count;if(total>maximumBytes)return Failure(UserFileNativeError::TooLarge,"Existing file grew beyond platform bounds.");hash.Add(buffer.data(),count);}
    if(expectedLength>=0&&total!=expectedLength)return Failure(UserFileNativeError::Conflict,"Referenced file length changed during reading.");UserFileResult result;result.Revision=hash.Finish();return result;
}
/// Derives an interprocess cooperative transaction lock from the canonical pinned root, including case folding.
WindowsFileHandle RootMutex(HANDLE root,UserFileResult& error) {
    std::wstring name(32768,L'\0');const DWORD length=GetFinalPathNameByHandleW(root,name.data(),static_cast<DWORD>(name.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    if(!length||length>=name.size()){error=SystemFailure(GetLastError());return WindowsFileHandle();}name.resize(length);CharUpperBuffW(name.data(),length);WindowsSha256 hash;hash.Add(reinterpret_cast<const uint8_t*>(name.data()),name.size()*sizeof(wchar_t));std::wstring lock=L"Local\\HelEngine.UserFiles.";const auto digest=hash.Finish();lock.append(digest.begin(),digest.end());WindowsFileHandle result(CreateMutexW(nullptr,FALSE,lock.c_str()));if(!result.Valid())error=SystemFailure(GetLastError());return result;
}
}
UserFileRequest::~UserFileRequest() { if(Reservation) { Reservation->Bytes.fetch_sub(ReservedBytes); Reservation->Count.fetch_sub(1); } }
void UserFileRequest::Cancel() noexcept {
    if(Writing) {
        auto expected=WriteDecision::Open;
        const bool preventedCommit=Decision.compare_exchange_strong(expected,WriteDecision::Canceled,std::memory_order_acq_rel);
        Canceled.store(true,std::memory_order_release);
        if(!preventedCommit) return;
    } else Canceled.store(true,std::memory_order_release);
    // The write hook only schedules native coordinator cancellation; it never performs filesystem work under this short handler lock.
    std::lock_guard lock(CancellationMutex); if(CancellationHandler) CancellationHandler();
}
bool UserFileRequest::TryBeginCommit() const noexcept {
    auto expected=WriteDecision::Open;
    return Decision.compare_exchange_strong(expected,WriteDecision::CommitStarted,std::memory_order_acq_rel);
}
void UserFileRequest::SetCancellationHandler(std::function<void()> handler) const {
    std::lock_guard lock(CancellationMutex); CancellationHandler=std::move(handler);
    if(IsCanceled()&&CancellationHandler) CancellationHandler();
}
const UserFileResult& UserFileRequest::Result() const { if(!IsReady()) throw std::logic_error("User file request is incomplete."); return Value; }
void UserFileRequest::Publish(UserFileResult result) { Value=std::move(result); Ready.store(true,std::memory_order_release); }
UserFileWorker::UserFileWorker(std::string root):InjectedRoot(std::move(root)) {
    if(InjectedRoot.empty()) throw std::invalid_argument("An explicit absolute user-files root is required.");
    try {for(size_t i=0;i<Threads.size();++i) Threads[i]=std::thread([this,i]{Run(i);});}
    catch(...) {{std::lock_guard lock(QueueMutex);Stopping=true;}Wake.notify_all();for(auto& thread:Threads) if(thread.joinable()) thread.join();throw;}
}
UserFileWorker::~UserFileWorker() {
    { std::lock_guard lock(QueueMutex); Stopping=true; for(auto& request:Active) if(request) request->Cancel(); for(auto& request:Queue) request->Cancel(); }
    Wake.notify_all(); for(auto& thread:Threads) thread.join();
}
std::shared_ptr<UserFileRequest> UserFileWorker::BeginList(const std::string& path,int limit) { return Begin(path,limit,true); }
std::shared_ptr<UserFileRequest> UserFileWorker::BeginRead(const std::string& path,int limit) { return Begin(path,limit,false); }
std::shared_ptr<UserFileRequest> UserFileWorker::Begin(const std::string& path,int limit,bool listing) {
    auto request=std::shared_ptr<UserFileRequest>(new UserFileRequest(path,limit,listing));
    if(!ValidPath(path,listing)) { request->Publish(Failure(UserFileNativeError::InvalidPath,"Expected a canonical relative Documents path.")); return request; }
    if(limit<=0||limit>(listing?MaximumEntries:MaximumReadBytes)) { request->Publish(Failure(UserFileNativeError::InvalidLimit,"Requested bound exceeds platform limits.")); return request; }
    const size_t reservation=listing?static_cast<size_t>(limit)*8192:static_cast<size_t>(limit)+1;
    std::lock_guard lock(QueueMutex);
    if(Stopping) { request->Cancel(); request->Publish(Failure(UserFileNativeError::Unavailable,"Document worker is stopping.")); return request; }
    if(Budget->Count.load()>=8||Budget->Bytes.load()+reservation>64*1024*1024) { request->Publish(Failure(UserFileNativeError::Busy,"Document request queue or retained-result budget is full.")); return request; }
    Budget->Count.fetch_add(1); Budget->Bytes.fetch_add(reservation); request->Reservation=Budget; request->ReservedBytes=reservation;
    Queue.push_back(request); Wake.notify_all(); return request;
}
void UserFileWorker::Run(size_t index) {
    for(;;) {
        std::shared_ptr<UserFileRequest> request;
        {
            std::unique_lock lock(QueueMutex);
            Wake.wait(lock,[this]{
                if(Stopping&&Queue.empty()) return true;
                if(Queue.empty()) return false;
                bool hasActive=false;
                for(const auto& active:Active) if(active) { if(active->Writing) return false; hasActive=true; }
                return !Queue.front()->Writing||!hasActive;
            });
            if(Stopping&&Queue.empty()) return;
            request=Queue.front(); Queue.pop_front(); Active[index]=request;
        }
        {
            UserFileResult result;
            try { if(!request->IsCanceled()) result=Execute(*request); }
            catch(const std::exception& e) { result=Failure(UserFileNativeError::IoError,e.what()); }
            if(request->IsCanceled()&&!result.Committed) result=request->Writing?Failure(UserFileNativeError::Canceled,"Publication canceled before commit."):UserFileResult();
            request->Publish(std::move(result));
        }
        { std::lock_guard lock(QueueMutex); Active[index].reset(); }
        Wake.notify_all();
    }
}
std::shared_ptr<UserFileRequest> UserFileWorker::RejectWrite(UserFileNativeError error,const std::string& message) {
    auto request=std::shared_ptr<UserFileRequest>(new UserFileRequest("",0,false));request->Writing=true;request->Publish(Failure(error,message));return request;
}
std::shared_ptr<UserFileRequest> UserFileWorker::BeginPublish(const std::string& path,const std::vector<uint8_t>& payload,const std::string& sha256,int64_t length,int maximumBytes) {
    return BeginWrite(path,payload,sha256,length,"",{},maximumBytes,false);
}
std::shared_ptr<UserFileRequest> UserFileWorker::BeginReplace(const std::string& path,const std::vector<uint8_t>& payload,const std::string& expectedRevision,const std::vector<Precondition>& preconditions,int maximumBytes) {
    return BeginWrite(path,payload,"",static_cast<int64_t>(payload.size()),expectedRevision,preconditions,maximumBytes,true);
}
std::shared_ptr<UserFileRequest> UserFileWorker::BeginWrite(const std::string& path,const std::vector<uint8_t>& payload,const std::string& sha256,int64_t length,const std::string& expectedRevision,const std::vector<Precondition>& preconditions,int maximumBytes,bool replacing) {
    auto request=std::shared_ptr<UserFileRequest>(new UserFileRequest("",maximumBytes,false));request->Writing=true;request->Replacing=replacing;
    if(!ValidPath(path,false)) {request->Publish(Failure(UserFileNativeError::InvalidPath,"Expected a canonical relative Documents path."));return request;}
    if(maximumBytes<=0||maximumBytes>(replacing?MaximumDescriptorBytes:MaximumImmutableBytes)) {request->Publish(Failure(UserFileNativeError::InvalidLimit,"Requested publication bound exceeds platform limits."));return request;}
    if(payload.size()>static_cast<size_t>(maximumBytes)) {request->Publish(Failure(UserFileNativeError::TooLarge,"Payload exceeds the requested byte bound."));return request;}
    if(length<0||static_cast<uint64_t>(length)!=payload.size()||!(replacing?ValidSha256(expectedRevision):ValidSha256(sha256))) {request->Publish(Failure(UserFileNativeError::InvalidPayload,"Expected exact payload length and canonical lowercase SHA256 identity."));return request;}
    if(preconditions.size()>MaximumPreconditions) {request->Publish(Failure(UserFileNativeError::InvalidLimit,"Too many file preconditions."));return request;}
    size_t reservation=payload.size()+path.size()+sha256.size()+expectedRevision.size()+sizeof(UserFileRequest);
    for(const auto& condition:preconditions) {
        if(!ValidPath(condition.RelativePath,false)) {request->Publish(Failure(UserFileNativeError::InvalidPath,"Precondition path is unsafe."));return request;}
        if(!ValidSha256(condition.Sha256)||condition.Length<0||condition.Length>MaximumImmutableBytes) {request->Publish(Failure(UserFileNativeError::InvalidPayload,"Invalid precondition content identity."));return request;}
        reservation+=sizeof(Precondition)+condition.RelativePath.size()+condition.Sha256.size();
    }
    std::lock_guard lock(QueueMutex);
    if(Stopping) {request->Publish(Failure(UserFileNativeError::Unavailable,"Document worker is stopping."));return request;}
    if(Budget->Count.load()>=8||Budget->Bytes.load()+reservation>64*1024*1024) {request->Publish(Failure(UserFileNativeError::Busy,"Document request queue or retained-result budget is full."));return request;}
    Budget->Count.fetch_add(1);Budget->Bytes.fetch_add(reservation);request->Reservation=Budget;request->ReservedBytes=reservation;
    request->Path=path;request->Payload=payload;request->PayloadSha256=sha256;request->PayloadLength=length;request->ExpectedRevision=expectedRevision;request->Preconditions=preconditions;
    Queue.push_back(request);Wake.notify_all();return request;
}

UserFileResult UserFileWorker::Execute(const UserFileRequest& request) {
    if(request.Writing)return ExecuteWrite(request);
    UserFileResult failure;std::vector<WindowsFileHandle> pins;
    const HANDLE root=OpenRoot(InjectedRoot,pins,failure);if(root==INVALID_HANDLE_VALUE)return failure;
    auto file=OpenRelative(root,request.Path,request.Listing,pins,failure);if(!file.Valid())return failure;
    return request.Listing?ListDirectory(file.Get(),request.Path,request.Limit,request):ReadContents(file.Get(),request.Limit,request);
}
UserFileResult UserFileWorker::ExecuteWrite(const UserFileRequest& request) {
    const std::string revision=PayloadDigest(request.Payload);
    if(!request.Replacing&&revision!=request.PayloadSha256)return Failure(UserFileNativeError::InvalidPayload,"Payload SHA256 differs from its immutable identity.");
    UserFileResult failure;std::vector<WindowsFileHandle> pins;
    const HANDLE root=OpenRoot(InjectedRoot,pins,failure,true);if(root==INVALID_HANDLE_VALUE)return failure;
    auto mutex=RootMutex(root,failure);if(!mutex.Valid())return failure;
    for(;;){if(request.IsCanceled())return Failure(UserFileNativeError::Canceled,"Publication canceled before commit.");const DWORD waited=WaitForSingleObject(mutex.Get(),50);if(waited==WAIT_OBJECT_0||waited==WAIT_ABANDONED)break;if(waited==WAIT_TIMEOUT)continue;return SystemFailure(GetLastError());}
    WindowsMutexLock lock(mutex.Get());
    // The mutex coordinates all backend publishers in this Windows session. Read handles deny byte writes;
    // external software which ignores this protocol can still rename files, just as with NSFileCoordinator.
    std::vector<WindowsFileHandle> assets;assets.reserve(request.Preconditions.size());
    for(const auto& expected:request.Preconditions){auto asset=OpenRelative(root,expected.RelativePath,false,pins,failure,FILE_SHARE_READ|FILE_SHARE_DELETE);if(!asset.Valid())return failure;auto identity=FileIdentity(asset.Get(),expected.Length,MaximumImmutableBytes,request);if(identity.Error!=UserFileNativeError::None)return identity;if(identity.Revision!=expected.Sha256)return Failure(UserFileNativeError::Conflict,"Referenced file SHA256 changed.");assets.push_back(std::move(asset));}
    const auto slash=request.Path.find_last_of('/');const auto parentPath=slash==std::string::npos?std::string():request.Path.substr(0,slash);const auto name=request.Path.substr(slash==std::string::npos?0:slash+1);std::wstring wideName;Wide(name,wideName);
    auto parent=OpenRelative(root,parentPath,true,pins,failure,FILE_SHARE_READ|FILE_SHARE_WRITE,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES|FILE_TRAVERSE|FILE_ADD_FILE);if(!parent.Valid())return failure;
    auto previous=OpenChild(parent.Get(),wideName,false,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,1,failure);
    const bool existed=previous.Valid();BY_HANDLE_FILE_INFORMATION previousInfo{};
    if(!existed&&failure.Error!=UserFileNativeError::NotFound)return failure;
    if(existed){if(!GetFileInformationByHandle(previous.Get(),&previousInfo))return SystemFailure(GetLastError());auto identity=FileIdentity(previous.Get(),request.Replacing?-1:request.PayloadLength,request.Replacing?MaximumDescriptorBytes:MaximumImmutableBytes,request);if(identity.Error!=UserFileNativeError::None)return identity;if(identity.Revision!=(request.Replacing?request.ExpectedRevision:revision))return Failure(UserFileNativeError::Conflict,"Destination revision differs from expected contents.");if(!request.Replacing){if(!request.TryBeginCommit())return Failure(UserFileNativeError::Canceled,"Publication canceled before commit.");identity.Committed=true;return identity;}}
    else if(request.Replacing)return Failure(UserFileNativeError::NotFound,"Descriptor no longer exists.");
    GUID id{};if(FAILED(CoCreateGuid(&id)))return Failure(UserFileNativeError::IoError,"Could not create a unique staging identity.");wchar_t uuid[40]{};if(!StringFromGUID2(id,uuid,40))return Failure(UserFileNativeError::IoError,"Could not format staging identity.");const std::wstring stageName=L".helengine-write-"+std::wstring(uuid);
    auto output=OpenChild(parent.Get(),stageName,false,GENERIC_WRITE|DELETE,FILE_SHARE_READ|FILE_SHARE_DELETE,2,failure);if(!output.Valid())return failure;WindowsStagedFile staged(output.Get());
    size_t offset=0;
    while(offset<request.Payload.size()){if(request.IsCanceled())return Failure(UserFileNativeError::Canceled,"Publication canceled before commit.");DWORD count=0;if(!WriteFile(output.Get(),request.Payload.data()+offset,static_cast<DWORD>(std::min<size_t>(65536,request.Payload.size()-offset)),&count,nullptr))return SystemFailure(GetLastError());if(!count)return Failure(UserFileNativeError::IoError,"Staging write made no progress.");offset+=count;}
    if(!FlushFileBuffers(output.Get()))return SystemFailure(GetLastError());
    // Revalidate every path identity immediately before rename, while retaining all no-write handles.
    for(size_t i=0;i<request.Preconditions.size();++i){auto current=OpenRelative(root,request.Preconditions[i].RelativePath,false,pins,failure,FILE_SHARE_READ|FILE_SHARE_DELETE);if(!current.Valid())return failure;BY_HANDLE_FILE_INFORMATION actual{},expected{};if(!GetFileInformationByHandle(current.Get(),&actual)||!GetFileInformationByHandle(assets[i].Get(),&expected))return SystemFailure(GetLastError());if(actual.dwVolumeSerialNumber!=expected.dwVolumeSerialNumber||actual.nFileIndexHigh!=expected.nFileIndexHigh||actual.nFileIndexLow!=expected.nFileIndexLow)return Failure(UserFileNativeError::Conflict,"Referenced file was replaced before commit.");}
    if(request.Replacing){auto current=OpenChild(parent.Get(),wideName,false,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,1,failure);if(!current.Valid())return failure;BY_HANDLE_FILE_INFORMATION info{};if(!GetFileInformationByHandle(current.Get(),&info))return SystemFailure(GetLastError());if(info.dwVolumeSerialNumber!=previousInfo.dwVolumeSerialNumber||info.nFileIndexHigh!=previousInfo.nFileIndexHigh||info.nFileIndexLow!=previousInfo.nFileIndexLow)return Failure(UserFileNativeError::Conflict,"Descriptor was replaced before commit.");auto identity=FileIdentity(current.Get(),-1,MaximumDescriptorBytes,request);if(identity.Error!=UserFileNativeError::None)return identity;if(identity.Revision!=request.ExpectedRevision)return Failure(UserFileNativeError::Conflict,"Descriptor bytes changed before commit.");}
    const size_t size=offsetof(FILE_RENAME_INFO,FileName)+wideName.size()*sizeof(wchar_t);std::vector<uint8_t> storage(size);auto* rename=reinterpret_cast<FILE_RENAME_INFO*>(storage.data());*reinterpret_cast<ULONG*>(rename)=request.Replacing?3u:0u;rename->RootDirectory=parent.Get();rename->FileNameLength=static_cast<DWORD>(wideName.size()*sizeof(wchar_t));std::copy(wideName.begin(),wideName.end(),rename->FileName);
    if(!request.TryBeginCommit())return Failure(UserFileNativeError::Canceled,"Publication canceled before commit.");
    // The Win32 wrapper rejects non-null RootDirectory; use the documented native information layout
    // to keep rename relative to the pinned directory instead of reopening a mutable absolute path.
    using SetInformation=NTSTATUS(NTAPI*)(HANDLE,PIO_STATUS_BLOCK,PVOID,ULONG,FILE_INFORMATION_CLASS);
    using ConvertStatus=ULONG(NTAPI*)(NTSTATUS);
    static const auto setInformation=reinterpret_cast<SetInformation>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtSetInformationFile"));
    static const auto convertStatus=reinterpret_cast<ConvertStatus>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlNtStatusToDosError"));
    if(!setInformation||!convertStatus)return Failure(UserFileNativeError::Unavailable,"Root-relative Windows rename API is unavailable.");
    IO_STATUS_BLOCK renameIo{};const NTSTATUS renamed=setInformation(output.Get(),&renameIo,rename,static_cast<ULONG>(storage.size()),static_cast<FILE_INFORMATION_CLASS>(65));
    if(renamed<0){const DWORD code=convertStatus(renamed);if(code==ERROR_ALREADY_EXISTS||code==ERROR_FILE_EXISTS)return Failure(UserFileNativeError::Conflict,"Immutable destination appeared before commit.");auto result=SystemFailure(code);result.Message+=" Atomic rename failed.";return result;}
    staged.Commit();UserFileResult result;result.Committed=true;result.Revision=revision;
    // Windows has no portable unprivileged directory fsync. Flush the renamed file and preserve committed
    // state if the filesystem reports a durability failure after its atomic namespace publication.
    if(!FlushFileBuffers(output.Get())){result.Error=UserFileNativeError::IoError;result.Message="Publication committed, but final file durability flush failed ("+std::to_string(GetLastError())+").";}
    return result;
}
}
