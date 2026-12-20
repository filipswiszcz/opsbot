#ifndef HOR_ARCHIVER_H
#define HOR_ARCHIVER_H

#include "common.h"

class dispatcher;
class requester;

struct backup {
    u32 depot_id;
    i32 commit_id;
    char depot_path[128];
};

enum class archiver_status : u8 {
    SUCCESS = 0,
    INIT_FAILED,
    AUTH_REQUIRED,
    COMPRESS_FAILED,
    UPLOAD_FAILED
};

class archiver final {
public:
    [[nodiscard]] archiver_status initialize(class dispatcher *dispatcher, class requester *requester) noexcept;
    [[nodiscard]] archiver_status save(void) noexcept;
private:
    dispatcher *dispatcher{nullptr};
    requester *requester{nullptr};

    static void _worker_execute_save(const u8 *data, void *context) noexcept;
};

#endif // !HOR_ARCHIVER_H