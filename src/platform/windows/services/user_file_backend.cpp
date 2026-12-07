#include "user_file_backend.hpp"
#include "user_file_operation.hpp"

namespace helengine::windows {
::IUserFileOperation* WindowsUserFileBackend::BeginList(HeCppString path,int32_t limit) { return new WindowsUserFileOperation(Worker.BeginList(path.raw(),limit)); }
::IUserFileOperation* WindowsUserFileBackend::BeginRead(HeCppString path,int32_t limit) { return new WindowsUserFileOperation(Worker.BeginRead(path.raw(),limit)); }
}
