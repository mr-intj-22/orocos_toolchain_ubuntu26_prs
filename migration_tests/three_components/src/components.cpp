// Three small components used by the Ubuntu 26.04 migration test.
//
//   Producer  --value/samples/text-->  Processor  --value/samples/text-->  Consumer
//
// Each one runs in its own deployer-corba process. All data therefore crosses
// process boundaries through the RTT CORBA transport.

#include <rtt/TaskContext.hpp>
#include <rtt/Port.hpp>
#include <rtt/Component.hpp>
#include <rtt/OperationCaller.hpp>
#include <rtt/SendHandle.hpp>
#include <rtt/Logger.hpp>

#include <algorithm>
#include <cctype>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

using namespace RTT;

namespace MigTest {

/// Source of the pipeline. Writes on request (produce) and periodically.
class Producer : public TaskContext {
    OutputPort<double> value_;
    OutputPort<std::vector<double> > samples_;
    OutputPort<std::string> text_;
    double step_;
    std::string label_;
    int cycles_;
    bool configured_once_;

    void emit() {
        ++cycles_;
        const double v = cycles_ * step_;
        value_.write(v);
        std::vector<double> s(3);
        s[0] = v; s[1] = 2 * v; s[2] = 3 * v;
        samples_.write(s);
        std::ostringstream os;
        os << label_ << ":" << cycles_;
        text_.write(os.str());
    }

public:
    Producer(const std::string& name)
        : TaskContext(name, PreOperational),
          value_("value"), samples_("samples"), text_("text"),
          step_(1.0), label_("sample"), cycles_(0), configured_once_(false)
    {
        ports()->addPort(value_).doc("Scalar sample");
        ports()->addPort(samples_).doc("Vector sample {v, 2v, 3v}");
        ports()->addPort(text_).doc("Text sample '<label>:<cycle>'");
        addProperty("step", step_).doc("Increment between two scalar samples");
        addProperty("label", label_).doc("Prefix of the text samples");
        addAttribute("cycles", cycles_);
        addOperation("produce", &Producer::produce, this, OwnThread)
            .doc("Write n samples on every port").arg("n", "Number of samples");
        addOperation("reset", &Producer::reset, this, OwnThread)
            .doc("Restart counting from zero");
        addOperation("wasConfigured", &Producer::wasConfigured, this, ClientThread);
    }

    bool configureHook() { configured_once_ = true; return step_ != 0.0; }
    void updateHook() { if (getPeriod() > 0.0) emit(); }

    int produce(int n) { for (int i = 0; i < n; ++i) emit(); return cycles_; }
    void reset() { cycles_ = 0; }
    bool wasConfigured() { return configured_once_; }
};

/// Middle of the pipeline. Scales numbers, upper-cases text.
class Processor : public TaskContext {
    InputPort<double> in_;
    InputPort<std::vector<double> > samples_in_;
    InputPort<std::string> text_in_;
    OutputPort<double> out_;
    OutputPort<std::vector<double> > samples_out_;
    OutputPort<std::string> text_out_;
    double gain_;
    int processed_;

public:
    Processor(const std::string& name)
        : TaskContext(name),
          in_("in"), samples_in_("samples_in"), text_in_("text_in"),
          out_("out"), samples_out_("samples_out"), text_out_("text_out"),
          gain_(2.0), processed_(0)
    {
        ports()->addEventPort(in_);
        ports()->addEventPort(samples_in_);
        ports()->addEventPort(text_in_);
        ports()->addPort(out_);
        ports()->addPort(samples_out_);
        ports()->addPort(text_out_);
        addProperty("gain", gain_).doc("Multiplier applied to every number");
        addAttribute("processed", processed_);
        addOperation("scale", &Processor::scale, this, ClientThread)
            .doc("Return x * gain (runs in the caller's thread)").arg("x", "Input");
        addOperation("scaleOwn", &Processor::scale, this, OwnThread)
            .doc("Return x * gain (runs in this component's thread)").arg("x", "Input");
        addOperation("describe", &Processor::describe, this, OwnThread)
            .doc("Return a text description; out-argument carries the gain")
            .arg("gain", "Receives the current gain");
        addOperation("resetCount", &Processor::resetCount, this, OwnThread);
    }

    void updateHook() {
        double v;
        while (in_.read(v) == NewData) { out_.write(v * gain_); ++processed_; }
        std::vector<double> s;
        while (samples_in_.read(s) == NewData) {
            for (std::size_t i = 0; i < s.size(); ++i) s[i] *= gain_;
            samples_out_.write(s);
        }
        std::string t;
        while (text_in_.read(t) == NewData) {
            std::transform(t.begin(), t.end(), t.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            text_out_.write(t);
        }
    }

    double scale(double x) { return x * gain_; }
    std::string describe(double& gain) { gain = gain_; return "processor:" + getName(); }
    void resetCount() { processed_ = 0; }
};

/// End of the pipeline. Records what arrives and can call the Processor.
class Consumer : public TaskContext {
    InputPort<double> in_;
    InputPort<std::vector<double> > samples_in_;
    InputPort<std::string> text_in_;
    int count_, vec_count_, text_count_;
    double sum_, last_, vec_sum_;
    std::string last_text_;

public:
    Consumer(const std::string& name)
        : TaskContext(name),
          in_("in"), samples_in_("samples_in"), text_in_("text_in"),
          count_(0), vec_count_(0), text_count_(0), sum_(0), last_(0), vec_sum_(0)
    {
        ports()->addEventPort(in_);
        ports()->addEventPort(samples_in_);
        ports()->addEventPort(text_in_);
        addOperation("count", &Consumer::count, this, OwnThread);
        addOperation("vecCount", &Consumer::vecCount, this, OwnThread);
        addOperation("textCount", &Consumer::textCount, this, OwnThread);
        addOperation("sum", &Consumer::sum, this, OwnThread);
        addOperation("last", &Consumer::last, this, OwnThread);
        addOperation("vecSum", &Consumer::vecSum, this, OwnThread);
        addOperation("lastText", &Consumer::lastText, this, OwnThread);
        addOperation("reset", &Consumer::reset, this, OwnThread);
        addOperation("askProcessor", &Consumer::askProcessor, this, OwnThread)
            .doc("Call the peer 'processor'.scale(x) and return its answer").arg("x", "Input");
        addOperation("askProcessorAsync", &Consumer::askProcessorAsync, this, OwnThread)
            .doc("Same as askProcessor, but with send() and collect()").arg("x", "Input");
    }

    void updateHook() {
        double v;
        while (in_.read(v) == NewData) { ++count_; sum_ += v; last_ = v; }
        std::vector<double> s;
        while (samples_in_.read(s) == NewData) {
            ++vec_count_;
            vec_sum_ += std::accumulate(s.begin(), s.end(), 0.0);
        }
        std::string t;
        while (text_in_.read(t) == NewData) { ++text_count_; last_text_ = t; }
    }

    int count() { return count_; }
    int vecCount() { return vec_count_; }
    int textCount() { return text_count_; }
    double sum() { return sum_; }
    double last() { return last_; }
    double vecSum() { return vec_sum_; }
    std::string lastText() { return last_text_; }
    void reset() {
        count_ = vec_count_ = text_count_ = 0;
        sum_ = last_ = vec_sum_ = 0;
        last_text_.clear();
    }

    double askProcessor(double x) {
        TaskContext* peer = getPeer("processor");
        if (!peer) return -1.0;
        OperationCaller<double(double)> scale = peer->getOperation("scale");
        scale.setCaller(engine());
        if (!scale.ready()) return -2.0;
        return scale(x);
    }

    double askProcessorAsync(double x) {
        TaskContext* peer = getPeer("processor");
        if (!peer) return -1.0;
        OperationCaller<double(double)> scale = peer->getOperation("scaleOwn");
        scale.setCaller(engine());
        if (!scale.ready()) return -2.0;
        SendHandle<double(double)> h = scale.send(x);
        double r = 0.0;
        if (h.collect(r) != SendSuccess) return -3.0;
        return r;
    }
};

} // namespace MigTest

ORO_LIST_COMPONENT_TYPE(MigTest::Producer)
ORO_LIST_COMPONENT_TYPE(MigTest::Processor)
ORO_LIST_COMPONENT_TYPE(MigTest::Consumer)
ORO_CREATE_COMPONENT_LIBRARY()
