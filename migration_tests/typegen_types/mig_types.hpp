#ifndef MIG_TYPES_HPP
#define MIG_TYPES_HPP

// User-defined data type. typegen (oroGen + typelib + castxml) reads this
// header and generates the RTT typekit and the CORBA and typelib transports.

#include <string>
#include <vector>

namespace mig_types {
    struct Sample {
        double value;
        int counter;
        std::vector<double> data;
        std::string label;
    };
}

#endif
