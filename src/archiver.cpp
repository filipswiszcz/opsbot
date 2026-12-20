#include "archiver.h"
#include "dispatcher.h"

archiver_status archiver::initialize(class dispatcher *dispatcher, class requester *requester) noexcept {
    if (dispatcher == nullptr || requester == nullptr) {
        return archiver_status::INIT_FAILED;
    }

    this->dispatcher = dispatcher;
    this->requester = requester;

    if (this->dispatcher->register_handler(task_type::BACKUP_DEPOT, &archiver::_worker_execute_save, this) != dispatcher_status::SUCCESS) {
        return archiver_status::INIT_FAILED;
    }

    return archiver_status::SUCCESS;
}

archiver_status archiver::save(void) noexcept {
    return archiver_status::SUCCESS;
}

void archiver::_worker_execute_save(const u8 *data, void *context) noexcept {}