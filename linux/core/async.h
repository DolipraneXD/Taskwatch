#pragma once
#include <QFuture>
#include <QtConcurrentRun>

namespace tw {

// Runs `work` on another thread, then `done` with its result on the thread of `context`. Nothing is called when
// `context` is gone by then.
template <class Work, class Done>
void RunAsync(QObject* context, Work work, Done done) {
    QtConcurrent::run(std::move(work)).then(context, std::move(done));
}

}  // namespace tw
