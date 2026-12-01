#ifndef ONBOARDING_H
#define ONBOARDING_H

void startOnboarding();
void stopOnboarding();
void handleWebServerLoop();

bool onboardingIsActive();
/** @brief True when no device has used the portal for 15 minutes (and no restart is pending). */
bool onboardingIdleTimedOut();

#endif // ONBOARDING_H