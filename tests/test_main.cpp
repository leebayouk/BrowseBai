#include "test_suites.hpp"
#include <iostream>

int main() {
    RunCoreLogicSuites();
    RunChromeUiSuites();
    RunV350HygieneSuites();
    RunV351OptimizationSuites();
    std::cout << "All BrowseBai v3.9.0 pure-logic tests passed (404 suites).\n";
    return 0;
}
