// Component that writes to an OCL real-time logging category on request.

#include <rtt/TaskContext.hpp>
#include <rtt/Component.hpp>
#include <rtt/Logger.hpp>
#include <rtt/rt_string.hpp>
#include <ocl/Category.hpp>
#include <log4cpp/HierarchyMaintainer.hh>

#include <string>

namespace MigTest {

class LogEmitter : public RTT::TaskContext {
    OCL::logging::Category* logger_;

public:
    LogEmitter(const std::string& name)
        : RTT::TaskContext(name),
          logger_(dynamic_cast<OCL::logging::Category*>(
              &log4cpp::Category::getInstance("mig.test")))
    {
        addOperation("emit", &LogEmitter::emit, this, RTT::OwnThread)
            .doc("Log the message at info and at debug level")
            .arg("message", "Text to log");
    }

    bool startHook() {
        if (!logger_)
            RTT::log(RTT::Error) << "category 'mig.test' is not an OCL category" << RTT::endlog();
        return logger_ != 0;
    }

    bool emit(const std::string& message) {
        if (!logger_) return false;
        logger_->info(RTT::rt_string("info: ") + RTT::rt_string(message.c_str()));
        logger_->debug(RTT::rt_string("debug: ") + RTT::rt_string(message.c_str()));
        return true;
    }
};

} // namespace MigTest

ORO_CREATE_COMPONENT(MigTest::LogEmitter)
