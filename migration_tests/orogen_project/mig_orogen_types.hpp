#ifndef MIG_OROGEN_TYPES_HPP
#define MIG_OROGEN_TYPES_HPP

#include <string>
#include <vector>

namespace mig_orogen {
    struct Sample {
        double value;
        int counter;
        std::vector<double> data;
        std::string label;
    };
}

#endif
