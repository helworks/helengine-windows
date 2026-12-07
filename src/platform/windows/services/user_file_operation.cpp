#include "user_file_operation.hpp"
#include "UserFileEntryKind.hpp"
#include <stdexcept>

namespace helengine::windows {
WindowsUserFileOperation::WindowsUserFileOperation(std::shared_ptr<UserFileRequest> request):Request(std::move(request)),OwnerThread(std::this_thread::get_id()) {}
WindowsUserFileOperation::~WindowsUserFileOperation() { if(Request) Request->Cancel(); }
void WindowsUserFileOperation::CheckThread() const { if(std::this_thread::get_id()!=OwnerThread) throw std::logic_error("User file operations must be consumed on their initiating thread."); }
::UserFileEntry* WindowsUserFileOperation::GetEntry(int32_t index) {
    CheckThread();
    if(index<0||static_cast<size_t>(index)>=Entries.size()) throw std::out_of_range("User file entry index.");
    return Entries[static_cast<size_t>(index)].get();
}
void WindowsUserFileOperation::Advance() {
    CheckThread();
    if(Status!=::UserFileOperationStatus::Pending||!Request) return;
    if(Request->IsCanceled()) { Cancel(); return; }
    if(!Request->IsReady()) return;
    const auto& result=Request->Result();
    Error=static_cast<::UserFileError>(result.Error); Message=result.Message;
    if(result.Error!=UserFileNativeError::None) { Status=::UserFileOperationStatus::Failed; return; }
    std::vector<std::unique_ptr<::UserFileEntry>> entries;
    entries.reserve(result.Entries.size());
    for(const auto& value:result.Entries) entries.emplace_back(std::make_unique<::UserFileEntry>(value.RelativePath,value.Name,static_cast<::UserFileEntryKind>(value.Kind),value.ModificationTimeUnixMilliseconds,value.SizeBytes));
    auto bytes=std::make_unique<Array<uint8_t>>(static_cast<int32_t>(result.Bytes.size()));
    for(size_t index=0;index<result.Bytes.size();++index) (*bytes)[static_cast<int32_t>(index)]=result.Bytes[index];
    Entries=std::move(entries); Bytes=std::move(bytes); Status=::UserFileOperationStatus::Succeeded;
}
void WindowsUserFileOperation::Cancel() {
    CheckThread();
    if(Request) Request->Cancel();
    Entries.clear(); Bytes.reset(); Message=HeCppString(); Error=::UserFileError::None; Status=::UserFileOperationStatus::Canceled;
}
void WindowsUserFileOperation::Dispose() { Cancel(); Request.reset(); }
}
