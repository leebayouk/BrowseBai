#include "test_suites.hpp"
#include <iostream>

int main() {
    RunCoreLogicSuites();
    RunChromeUiSuites();
    RunV350HygieneSuites();
    RunV351OptimizationSuites();
    std::cout << "All BrowseBai v3.6.8 pure-logic tests passed (301 suites).\n";
    return 0;
}
