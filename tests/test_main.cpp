#include "test_suites.hpp"
#include <iostream>

int main() {
    RunCoreLogicSuites();
    RunChromeUiSuites();
    RunV350HygieneSuites();
    RunV351OptimizationSuites();
    std::cout << "All BrowseBai v4.1.1 pure-logic tests passed (346 suites).\n";
    return 0;
}
