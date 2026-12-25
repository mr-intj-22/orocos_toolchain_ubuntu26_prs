// Checker for the three-component CORBA test.
//
// Connects to the "producer", "processor" and "consumer" components through
// the CORBA naming service, wires them together, drives them and verifies the
// results. Every check prints one PASS/FAIL line; the exit code is the number
// of failed checks.

#include <rtt/os/main.h>
#include <rtt/TaskContext.hpp>
#include <rtt/Port.hpp>
#include <rtt/Property.hpp>
#include <rtt/Attribute.hpp>
#include <rtt/OperationCaller.hpp>
#include <rtt/SendHandle.hpp>
#include <rtt/ConnPolicy.hpp>
#include <rtt/Activity.hpp>
#include <rtt/transports/corba/TaskContextProxy.hpp>
#include <rtt/transports/corba/TaskContextServer.hpp>

#include <unistd.h>
#include <cmath>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace RTT;

namespace {

int g_pass = 0, g_fail = 0;

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "PASS  " : "FAIL  ") << what << std::endl;
    ok ? ++g_pass : ++g_fail;
}

bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

// Poll until cond() holds or the timeout (seconds) expires.
bool waitFor(const std::function<bool()>& cond, double timeout = 5.0) {
    for (int i = 0; i < static_cast<int>(timeout * 100); ++i) {
        if (cond()) return true;
        usleep(10000);
    }
    return cond();
}

TaskContext* connectProxy(const std::string& name) {
    TaskContext* tc = 0;
    // The three server processes start in parallel, so give them a moment.
    waitFor([&]() { tc = corba::TaskContextProxy::Create(name, false); return tc != 0; }, 20.0);
    return tc;
}

template <class Sig>
OperationCaller<Sig> op(TaskContext* peer, const std::string& name, TaskContext& caller) {
    OperationCaller<Sig> c = peer->getOperation(name);
    c.setCaller(caller.engine());
    return c;
}

bool connect(TaskContext* from, const std::string& out, TaskContext* to, const std::string& in,
             const ConnPolicy& policy) {
    base::PortInterface* po = from->ports()->getPort(out);
    base::PortInterface* pi = to->ports()->getPort(in);
    return po && pi && po->connectTo(pi, policy);
}

} // namespace

int ORO_main(int argc, char** argv)
{
    if (!corba::TaskContextProxy::InitOrb(argc, argv)) {
        std::cout << "FAIL  could not initialise the ORB" << std::endl;
        return 1;
    }
    corba::TaskContextServer::ThreadOrb();

    // A local component: gives us an execution engine to call from, and a
    // port to tap into the remote data flow. It lives on the heap so that it
    // can be destroyed before the ORB is shut down.
    TaskContext* local_ptr = new TaskContext("checker");
    TaskContext& local = *local_ptr;
    InputPort<double> tap("tap");
    local.ports()->addPort(tap);
    local.setActivity(new Activity(0, 0.0));
    local.start();
    corba::TaskContextServer::Create(&local, /* use_naming = */ false);

    std::cout << "== 1. Discovery through the naming service" << std::endl;
    TaskContext* producer = connectProxy("producer");
    TaskContext* processor = connectProxy("processor");
    TaskContext* consumer = connectProxy("consumer");
    check(producer != 0, "proxy for 'producer' created");
    check(processor != 0, "proxy for 'processor' created");
    check(consumer != 0, "proxy for 'consumer' created");
    if (!producer || !processor || !consumer) {
        std::cout << "SUMMARY " << g_pass << " passed, " << g_fail << " failed" << std::endl;
        return g_fail;
    }
    check(producer->getName() == "producer" && processor->getName() == "processor" &&
          consumer->getName() == "consumer", "remote component names match");

    std::cout << "== 2. Remote interface introspection" << std::endl;
    check(producer->ports()->getPort("value") && producer->ports()->getPort("samples") &&
          producer->ports()->getPort("text"), "producer ports visible");
    check(processor->ports()->getPort("in") && processor->ports()->getPort("out"),
          "processor ports visible");
    check(producer->provides()->hasMember("produce"), "producer operation 'produce' visible");
    check(processor->provides()->hasMember("scale") &&
          processor->provides()->hasMember("scaleOwn"), "processor operations visible");
    check(consumer->provides()->hasMember("askProcessor"), "consumer operations visible");
    check(processor->properties()->getProperty("gain") != 0, "processor property 'gain' visible");
    check(producer->getAttribute("cycles") != 0, "producer attribute 'cycles' visible");
    check(!producer->provides()->hasMember("no_such_operation"),
          "unknown operation is not reported");

    std::cout << "== 3. Remote life cycle" << std::endl;
    check(producer->getTaskState() == base::TaskCore::PreOperational,
          "producer starts PreOperational");
    check(!producer->start(), "producer cannot start before configure");
    check(producer->configure(), "producer.configure()");
    OperationCaller<bool()> wasConfigured = op<bool()>(producer, "wasConfigured", local);
    check(wasConfigured.ready() && wasConfigured(), "producer configureHook really ran");
    check(producer->start() && producer->isRunning(), "producer.start()");
    check(processor->start() && processor->isRunning(), "processor.start()");
    check(consumer->start() && consumer->isRunning(), "consumer.start()");

    std::cout << "== 4. Remote properties and attributes" << std::endl;
    Property<double> gain = processor->properties()->getProperty("gain");
    check(gain.ready() && near(gain.get(), 2.0), "read processor.gain (default 2.0)");
    gain.set(3.0);
    Property<double> gain_again = processor->properties()->getProperty("gain");
    check(near(gain_again.get(), 3.0), "write processor.gain = 3.0 and read it back");
    Property<std::string> label = producer->properties()->getProperty("label");
    check(label.ready() && label.get() == "sample", "read producer.label (string)");
    label.set("ubuntu26");
    Property<std::string> label_again = producer->properties()->getProperty("label");
    check(label_again.get() == "ubuntu26", "write producer.label and read it back");
    Property<double> step = producer->properties()->getProperty("step");
    step.set(0.5);
    Attribute<int> cycles = producer->getAttribute("cycles");
    check(cycles.ready() && cycles.get() == 0, "read producer.cycles attribute (0)");

    std::cout << "== 5. Remote operation calls" << std::endl;
    OperationCaller<double(double)> scale = op<double(double)>(processor, "scale", local);
    check(scale.ready() && near(scale(7.0), 21.0), "processor.scale(7) == 21 (ClientThread)");
    OperationCaller<double(double)> scaleOwn = op<double(double)>(processor, "scaleOwn", local);
    check(scaleOwn.ready() && near(scaleOwn(4.0), 12.0), "processor.scaleOwn(4) == 12 (OwnThread)");
    {
        SendHandle<double(double)> h = scaleOwn.send(5.0);
        double r = 0.0;
        check(h.collect(r) == SendSuccess && near(r, 15.0), "send() + collect() returns 15");
    }
    {
        OperationCaller<std::string(double&)> describe =
            op<std::string(double&)>(processor, "describe", local);
        double g = 0.0;
        std::string d = describe.ready() ? describe(g) : std::string();
        check(d == "processor:processor" && near(g, 3.0),
              "string return value and reference out-argument");
    }

    std::cout << "== 6. Data flow across three processes (buffered)" << std::endl;
    const ConnPolicy buf = ConnPolicy::buffer(64);
    check(connect(producer, "value", processor, "in", buf), "connect producer.value -> processor.in");
    check(connect(processor, "out", consumer, "in", buf), "connect processor.out -> consumer.in");
    check(connect(producer, "samples", processor, "samples_in", buf),
          "connect producer.samples -> processor.samples_in");
    check(connect(processor, "samples_out", consumer, "samples_in", buf),
          "connect processor.samples_out -> consumer.samples_in");
    check(connect(producer, "text", processor, "text_in", buf),
          "connect producer.text -> processor.text_in");
    check(connect(processor, "text_out", consumer, "text_in", buf),
          "connect processor.text_out -> consumer.text_in");
    check(producer->ports()->getPort("value")->connected(), "producer.value reports connected");

    OperationCaller<int(int)> produce = op<int(int)>(producer, "produce", local);
    OperationCaller<int()> count = op<int()>(consumer, "count", local);
    OperationCaller<int()> vecCount = op<int()>(consumer, "vecCount", local);
    OperationCaller<int()> textCount = op<int()>(consumer, "textCount", local);
    OperationCaller<double()> sum = op<double()>(consumer, "sum", local);
    OperationCaller<double()> last = op<double()>(consumer, "last", local);
    OperationCaller<double()> vecSum = op<double()>(consumer, "vecSum", local);
    OperationCaller<std::string()> lastText = op<std::string()>(consumer, "lastText", local);
    OperationCaller<void()> resetConsumer = op<void()>(consumer, "reset", local);
    OperationCaller<void()> resetProducer = op<void()>(producer, "reset", local);

    const int N = 20;
    check(produce.ready() && produce(N) == N, "producer.produce(20) returns 20");
    check(waitFor([&]() { return count() == N && vecCount() == N && textCount() == N; }),
          "consumer received 20 scalars, 20 vectors and 20 strings");
    // value_i = i * step(0.5), scaled by gain(3): sum = 1.5 * N(N+1)/2 = 315
    check(near(sum(), 0.5 * 3.0 * N * (N + 1) / 2.0), "scalar sum is 315 (step 0.5 x gain 3)");
    check(near(last(), 0.5 * 3.0 * N), "last scalar is 30");
    // each vector is {v, 2v, 3v} = 6v, so the vector sum is 6 x 315 = 1890
    check(near(vecSum(), 6.0 * 315.0), "std::vector<double> payload sum is 1890");
    check(lastText() == "UBUNTU26:20", "string payload is 'UBUNTU26:20'");
    Attribute<int> cycles_now = producer->getAttribute("cycles");
    check(cycles_now.get() == N, "producer.cycles attribute is now 20");
    Attribute<int> processed = processor->getAttribute("processed");
    check(processed.get() == N, "processor.processed attribute is 20");

    std::cout << "== 7. Component-to-component calls (consumer -> processor)" << std::endl;
    check(consumer->addPeer(processor), "consumer.addPeer(processor) through proxies");
    {
        corba::TaskContextProxy* cp = dynamic_cast<corba::TaskContextProxy*>(consumer);
        // server() does not hand out a reference of its own: duplicate it.
        corba::CTaskContext_var srv =
            cp ? corba::CTaskContext::_duplicate(cp->server()) : corba::CTaskContext::_nil();
        check(!CORBA::is_nil(srv) && srv->hasPeer("processor"),
              "consumer process now lists 'processor' as a peer");
    }
    OperationCaller<double(double)> ask = op<double(double)>(consumer, "askProcessor", local);
    check(ask.ready() && near(ask(14.0), 42.0), "consumer.askProcessor(14) == 42 (call)");
    OperationCaller<double(double)> askAsync =
        op<double(double)>(consumer, "askProcessorAsync", local);
    check(askAsync.ready() && near(askAsync(10.0), 30.0),
          "consumer.askProcessorAsync(10) == 30 (send + collect)");

    std::cout << "== 8. Remote port to a local port" << std::endl;
    check(processor->ports()->getPort("out")->connectTo(&tap, ConnPolicy::buffer(8)),
          "connect processor.out -> checker.tap");
    resetConsumer();
    resetProducer();
    produce(3);
    {
        std::vector<double> got;
        waitFor([&]() {
            double v;
            while (tap.read(v) == NewData) got.push_back(v);
            return got.size() == 3;
        });
        check(got.size() == 3 && near(got[0], 1.5) && near(got[1], 3.0) && near(got[2], 4.5),
              "checker.tap received 1.5, 3.0, 4.5");
    }
    check(waitFor([&]() { return count() == 3; }), "consumer still receives the same 3 samples");
    tap.disconnect();

    std::cout << "== 9. Disconnect and unbuffered (data) connection" << std::endl;
    producer->ports()->getPort("value")->disconnect();
    check(!producer->ports()->getPort("value")->connected(), "producer.value disconnected");
    resetConsumer();
    produce(5);
    usleep(300000);
    check(count() == 0, "no scalar reaches the consumer after disconnect");
    check(connect(producer, "value", processor, "in", ConnPolicy::data()),
          "reconnect producer.value -> processor.in with a data connection");
    resetProducer();
    produce(1);
    check(waitFor([&]() { return count() >= 1; }) && near(last(), 1.5),
          "data connection delivers the latest sample (1.5)");

    std::cout << "== 10. Periodic execution" << std::endl;
    resetConsumer();
    resetProducer();
    OperationCaller<bool(double)> setPeriod = op<bool(double)>(producer, "setPeriod", local);
    check(producer->stop() && setPeriod.ready() && setPeriod(0.01) && producer->start(),
          "producer switched to a 10 ms period");
    usleep(500000);
    check(producer->stop(), "producer.stop()");
    {
        Attribute<int> c = producer->getAttribute("cycles");
        const int produced = c.get();
        check(produced >= 20 && produced <= 80,
              "about 50 cycles ran in 0.5 s (got " + std::to_string(produced) + ")");
        check(waitFor([&]() { return textCount() == produced; }),
              "consumer received every periodic text sample");
    }

    std::cout << "== 11. Shutdown through the proxies" << std::endl;
    check(consumer->stop() && !consumer->isRunning(), "consumer.stop()");
    check(processor->stop() && !processor->isRunning(), "processor.stop()");
    check(producer->cleanup() && producer->getTaskState() == base::TaskCore::PreOperational,
          "producer.cleanup() returns it to PreOperational");

    std::cout << "SUMMARY " << g_pass << " passed, " << g_fail << " failed" << std::endl;

    // Tear down in the order the RTT tests use: components and proxies first,
    // then the ORB.
    local.stop();
    delete producer;
    delete processor;
    delete consumer;
    delete local_ptr;
    corba::TaskContextServer::ShutdownOrb();
    corba::TaskContextServer::DestroyOrb();
    std::cout << "SHUTDOWN clean" << std::endl;
    return g_fail;
}
