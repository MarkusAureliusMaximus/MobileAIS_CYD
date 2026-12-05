#pragma once
void webBegin();
void webService();
void webLoadSettings();
void webSetPassword(const char* pw);  // "" = login off
bool webPasswordOn();
