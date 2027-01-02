#include "test_suites.hpp"
#include <iostream>

int main() {
    RunCoreLogicSuites();
    RunChromeUiSuites();
    RunV350HygieneSuites();
    RunV351OptimizationSuites();
    std::cout << "All BrowseBai v4.4.0 pure-logic tests passed (366 suites).\n";
    return 0;
}
