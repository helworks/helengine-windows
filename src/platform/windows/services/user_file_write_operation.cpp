#include "user_file_write_operation.hpp"
#include <stdexcept>
namespace helengine::windows {
WindowsUserFileWriteOperation::WindowsUserFileWriteOperation(std::shared_ptr<UserFileRequest> request):Request(std::move(request)),OwnerThread(std::this_thread::get_id()) {}
WindowsUserFileWriteOperation::~WindowsUserFileWriteOperation() { if(Request) Request->Cancel(); }
void WindowsUserFileWriteOperation::CheckThread() const { if(std::this_thread::get_id()!=OwnerThread) throw std::logic_error("User file writes must be consumed on their initiating thread."); }
void WindowsUserFileWriteOperation::Advance() {
    CheckThread();if(Status!=::UserFileOperationStatus::Pending||!Request||!Request->IsReady()) return;
    const auto& result=Request->Result();
    Committed=result.Committed;Revision=Committed?result.Revision:std::string();Error=static_cast<::UserFileError>(result.Error);Message=result.Message;
    Status=result.Error==UserFileNativeError::None?::UserFileOperationStatus::Succeeded:result.Error==UserFileNativeError::Canceled?::UserFileOperationStatus::Canceled: ::UserFileOperationStatus::Failed;
}
void WindowsUserFileWriteOperation::Cancel() { CheckThread();if(Status==::UserFileOperationStatus::Pending&&Request) Request->Cancel(); }
void WindowsUserFileWriteOperation::Dispose() { CheckThread();Cancel();Advance();if(Status!=::UserFileOperationStatus::Pending) Request.reset(); }
}
