#include <filesystem>
#include <sys/types.h>
void DescribeFile(const std::filesystem::path &display_path, uid_t owner);
void DescribeError(int error_code, int frame_number);
