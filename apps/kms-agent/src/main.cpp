#include "AgentApplication.hpp"

int main(int argc, char* argv[]) {
    kms::agent::AgentApplication app;
    return app.run(argc, argv);
}
