#ifdef __APPLE__
#import <Cocoa/Cocoa.h>
#import "MacKmsApiClient.hpp"
#import <ApplicationServices/ApplicationServices.h>
#include "NativeDesktopApp.hpp"
#include "core/common/Types.hpp"
#include "core/common/PathManager.hpp"
#include "core/common/Constants.hpp"
#import <objc/runtime.h>
#include <string>
#include <vector>
#include <memory>
#include <chrono>
#include <algorithm>
#include <thread>

using namespace kms::console::gui;
using kms::console::api::KmsApiClient;
#include "apps/kms-console/api/FrameRefreshManager.hpp"

static inline std::string nsToStdString(id val, const char *defaultVal = "") {
    if (!val || val == [NSNull null]) return defaultVal;
    if ([val isKindOfClass:[NSString class]]) {
        return [(NSString *)val UTF8String];
    }
    return defaultVal;
}

// -------------------------------------------------------------------------------------------------
// Modern Color & Drawing Utilities
// -------------------------------------------------------------------------------------------------
static inline NSColor* NSColorFromRGB(int r, int g, int b, CGFloat a = 1.0) {
    return [NSColor colorWithSRGBRed:r / 255.0 green:g / 255.0 blue:b / 255.0 alpha:a];
}

static void drawRoundedCard(NSRect rect, CGFloat radius, NSColor *bgColor, NSColor *borderColor, CGFloat borderWidth = 1.0) {
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:rect xRadius:radius yRadius:radius];
    if (bgColor) {
        [bgColor setFill];
        [path fill];
    }
    if (borderColor && borderWidth > 0) {
        [borderColor setStroke];
        [path setLineWidth:borderWidth];
        [path stroke];
    }
}

static void drawText(NSString *text, NSRect rect, NSFont *font, NSColor *color, NSTextAlignment align = NSTextAlignmentLeft) {
    if (!text || text.length == 0) return;
    NSMutableParagraphStyle *style = [[NSMutableParagraphStyle alloc] init];
    style.alignment = align;
    style.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary *attrs = @{
        NSFontAttributeName: font,
        NSForegroundColorAttributeName: color,
        NSParagraphStyleAttributeName: style
    };
    NSRect textRect = [text boundingRectWithSize:rect.size options:NSStringDrawingUsesLineFragmentOrigin attributes:attrs];
    CGFloat yOffset = (rect.size.height - textRect.size.height) / 2.0;
    if (yOffset < 0) yOffset = 0;
    NSRect drawRc = NSMakeRect(rect.origin.x, rect.origin.y + yOffset, rect.size.width, textRect.size.height);
    [text drawInRect:drawRc withAttributes:attrs];
}

static void drawButton(NSRect rect, NSString *text, NSColor *bgColor, NSColor *textColor, NSFont *font, CGFloat radius = 8.0, NSColor *borderColor = nil) {
    drawRoundedCard(rect, radius, bgColor, borderColor ? borderColor : bgColor, borderColor ? 1.0 : 0.0);
    drawText(text, rect, font, textColor, NSTextAlignmentCenter);
}

static void drawPill(NSRect rect, NSString *text, NSColor *bgColor, NSColor *textColor, NSFont *font) {
    CGFloat radius = rect.size.height / 2.0;
    drawRoundedCard(rect, radius, bgColor, nil, 0);
    drawText(text, rect, font, textColor, NSTextAlignmentCenter);
}

static void drawDot(NSPoint center, CGFloat radius, NSColor *color) {
    NSRect r = NSMakeRect(center.x - radius, center.y - radius, radius * 2.0, radius * 2.0);
    NSBezierPath *p = [NSBezierPath bezierPathWithOvalInRect:r];
    [color setFill];
    [p fill];
}

static void drawMetricStatCard(NSRect rc, NSString *label, NSString *value, NSString *subtext, NSColor *accentColor, NSFont *headerFont, NSFont *subFont, NSFont *smallFont) {
    drawRoundedCard(rc, 12, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    // Left Accent Strip
    NSRect accRc = NSMakeRect(rc.origin.x + 2, rc.origin.y + 8, 4, rc.size.height - 16);
    [accentColor setFill];
    NSRectFill(accRc);

    // Label
    drawText(label, NSMakeRect(rc.origin.x + 16, rc.origin.y + 8, rc.size.width - 24, 18), subFont, NSColorFromRGB(100, 116, 139), NSTextAlignmentLeft);

    // Value
    drawText(value, NSMakeRect(rc.origin.x + 16, rc.origin.y + 28, rc.size.width - 24, 26), headerFont, NSColorFromRGB(15, 23, 42), NSTextAlignmentLeft);

    // Subtext
    if (subtext && subtext.length > 0) {
        drawText(subtext, NSMakeRect(rc.origin.x + 16, rc.origin.y + 54, rc.size.width - 24, 16), smallFont, NSColorFromRGB(148, 163, 184), NSTextAlignmentLeft);
    }
}

// -------------------------------------------------------------------------------------------------
// Data Models for Native macOS GUI (Populated Exclusively via KMS REST API)
// -------------------------------------------------------------------------------------------------
struct UiUserRecord {
    std::string userId;
    std::string email;
    std::string fullName;
    std::string role;
    std::string department;
    std::string registrationNumber;
    std::string employeeId;
    std::string courseCoordinator;
    std::string assignedClassName;
    std::string macAddress;
    std::string ipOrHostname;
    bool isActive{true};
};

struct UiClassRecord {
    std::string classId;
    std::string courseCode;
    std::string courseName;
    std::string section;
    std::string labRoom;
    std::string scheduleTiming;
    std::string assignedFacultyEmail;
    std::string assignedFacultyName;
    int studentCount{0};
};

struct UiAuditEvent {
    std::string eventId;
    std::string timestamp;
    std::string actorId;
    std::string actorRole;
    std::string action;
    std::string outcome;
    std::string detailsJson;
    std::string ipAddress;
};

enum class ServerConnectionState {
    Connecting,         // CONNECTING
    Online,             // ONLINE
    Offline,            // OFFLINE
    AuthError,          // AUTHENTICATION ERROR
    ServerError         // SERVER ERROR
};
using ServerState = ServerConnectionState;

// -------------------------------------------------------------------------------------------------
// KMSDesktopView: Real API-Driven KMS macOS Native Client View
// -------------------------------------------------------------------------------------------------
@interface KMSDesktopView : NSView <NSTextFieldDelegate> {
@public
    ServerConnectionState m_serverState;
    BOOL m_isCheckingReadiness;
    NSString *m_configuredHost;
    uint16_t m_configuredPort;
    NSImage *m_logoImage;

    BOOL m_isAuthenticated;
    kms::core::UserRole m_userRole;
    std::string m_authEmail;
    std::string m_authFullName;
    std::string m_authRoleString;
    std::string m_loginErrorMessage;
    // Phase 4: loading guard (prevent duplicate requests) + first-run flag.
    // Network is already async (NSURLSession); the setup screen is an explicit
    // NSAlert sheet — never an invisible side effect of ordinary login.
    BOOL m_loginInProgress;
    BOOL m_requiresSetup;

    AdminTab m_activeAdminTab;
    FacultyTab m_activeFacultyTab;
    StudentTab m_activeStudentTab;

    std::vector<UiStationCard> m_stations;
    std::vector<UiUserRecord> m_adminUsers;
    std::vector<UiClassRecord> m_adminClasses;
    std::vector<UiAuditEvent> m_auditEvents;
    std::vector<UiClassRecord> m_facultyClasses;
    std::vector<UiUserRecord> m_facultyRoster;

    BOOL m_focusModalActive;
    int m_focusStationIndex;
    BOOL m_isRemoteControlActive;
    BOOL m_studentHandRaised;
    BOOL m_studentHasActiveSession;

    std::string m_activeCourseCode;
    std::string m_activeCourseName;
    std::string m_activeSection;
    std::string m_activeTiming;
    std::string m_activeRoom;
    std::string m_activeFacultyName;
    std::string m_activeFacultyEmail;

    NSTimer *m_refreshTimer;
}

@property (strong) NSTextField *emailField;
@property (strong) NSSecureTextField *passwordField;
@property (strong) NSButton *signInButton;
@property (strong) NSButton *settingsButton;
@property (strong) NSButton *retryButton;
@property (strong) NSButton *quitButton;

- (void)loadLogoImage;
- (void)checkServerReadiness;
- (void)performLogin;
- (void)promptFirstRunSetupWithEmail:(NSString *)email;
- (void)continueMacLoginWithEmail:(NSString *)email password:(NSString *)pass;
- (void)applyMacLoginRecord:(NSDictionary *)userRecord fallbackEmail:(NSString *)email;
- (void)promptForcedPasswordChangeModalForEmail:(NSString *)email currentPassword:(NSString *)currentPassword record:(NSDictionary *)userRecord;
- (void)performLogout;
- (void)refreshData;
- (void)updateControlsVisibility;
- (void)promptEditFacultyModal:(const UiUserRecord &)u;
- (void)promptDeleteFacultyModal:(const UiUserRecord &)u;
- (void)promptEditStudentModal:(const UiUserRecord &)u;
- (void)promptDeleteStudentModal:(const UiUserRecord &)u;
- (void)promptAssignFacultyModal;
- (void)promptAssignStudentModal;
- (void)promptEditClassModal:(const UiClassRecord &)c;
- (void)promptDeleteClassModal:(const UiClassRecord &)c;
- (void)promptEditDeviceModal:(const UiStationCard &)st;
- (void)promptDeleteDeviceModal:(const UiStationCard &)st;
- (instancetype)initWithFrame:(NSRect)frameRect host:(NSString *)host port:(uint16_t)port;
- (instancetype)initWithFrame:(NSRect)frameRect port:(uint16_t)port;
- (BOOL)acceptsFirstResponder;
- (BOOL)becomeFirstResponder;
- (void)keyDown:(NSEvent *)event;
- (void)keyUp:(NSEvent *)event;
- (void)flagsChanged:(NSEvent *)event;
- (void)rightMouseDown:(NSEvent *)event;
- (void)scrollWheel:(NSEvent *)event;
- (NSString *)takeoverDeviceIdIfActive;
@end

@implementation KMSDesktopView

- (BOOL)isFlipped {
    return YES; // Coordinates originate at top-left: 0,0 is top-left
}

- (void)loadLogoImage {
    if (m_logoImage) return;
    NSMutableArray *possiblePaths = [NSMutableArray array];
    NSString *bundleRes = [[NSBundle mainBundle] pathForResource:@"kms_logo" ofType:@"png"];
    if (bundleRes) [possiblePaths addObject:bundleRes];
    NSString *resPath = [[NSBundle mainBundle] resourcePath];
    if (resPath) {
        [possiblePaths addObject:[resPath stringByAppendingPathComponent:@"assets/kms_logo.png"]];
        [possiblePaths addObject:[resPath stringByAppendingPathComponent:@"kms_logo.png"]];
    }
    NSString *bundlePath = [[NSBundle mainBundle] bundlePath];
    if (bundlePath) {
        [possiblePaths addObject:[bundlePath stringByAppendingPathComponent:@"Contents/Resources/assets/kms_logo.png"]];
        [possiblePaths addObject:[bundlePath stringByAppendingPathComponent:@"Contents/Resources/kms_logo.png"]];
    }
    [possiblePaths addObject:@"assets/kms_logo.png"];
    [possiblePaths addObject:@"../../assets/kms_logo.png"];
    [possiblePaths addObject:@"../../../assets/kms_logo.png"];
    std::string binDir = kms::core::PathManager::instance().getBinDirectory();
    [possiblePaths addObject:[NSString stringWithUTF8String:(binDir + "/../../assets/kms_logo.png").c_str()]];
    [possiblePaths addObject:[NSString stringWithUTF8String:(binDir + "/../../../assets/kms_logo.png").c_str()]];

    for (NSString *p in possiblePaths) {
        if (p && [[NSFileManager defaultManager] fileExistsAtPath:p]) {
            m_logoImage = [[NSImage alloc] initWithContentsOfFile:p];
            if (m_logoImage) break;
        }
    }
}

- (instancetype)initWithFrame:(NSRect)frameRect host:(NSString *)host port:(uint16_t)port {
    self = [super initWithFrame:frameRect];
    if (self) {
        NSString *seedHost = host;
        uint16_t seedPort = port;
        @try {
            std::string cfgHost = kms::console::api::KmsApiClient::instance().getServerHost();
            uint16_t cfgPort = kms::console::api::KmsApiClient::instance().getServerPort();
            if (!cfgHost.empty()) {
                seedHost = [NSString stringWithUTF8String:cfgHost.c_str()];
            }
            if (cfgPort > 0) {
                seedPort = cfgPort;
            }
        } @catch (...) {
        }
        if (!seedHost) {
            seedHost = @"";
        }
        if (seedPort == 0) {
            seedPort = 8080;
        }
        m_configuredHost = [seedHost copy];
        m_configuredPort = seedPort;
        [[MacKmsApiClient sharedClient] updateServerHost:m_configuredHost port:m_configuredPort];

        m_isCheckingReadiness = NO;
        if (m_configuredHost.length == 0) {
            m_serverState = ServerConnectionState::Offline;
            m_loginErrorMessage = "No KMS Central Server configured. Click 'Campus Server Connection Settings' to set server endpoint.";
        } else {
            m_serverState = ServerConnectionState::Connecting;
        }
        m_isAuthenticated = NO;
        m_userRole = kms::core::UserRole::Unknown;
        m_activeAdminTab = AdminTab::FacultyData;
        m_activeFacultyTab = FacultyTab::LiveGrid;
        m_activeStudentTab = StudentTab::ActiveSession;
        m_focusModalActive = NO;
        m_focusStationIndex = -1;
        m_isRemoteControlActive = NO;
        m_studentHandRaised = NO;
        m_studentHasActiveSession = NO;

        m_activeCourseCode.clear();
        m_activeCourseName.clear();
        m_activeSection.clear();
        m_activeTiming.clear();
        m_activeRoom.clear();
        m_activeFacultyName.clear();
        m_activeFacultyEmail.clear();

        [self loadLogoImage];
        [self initLoginControls];
        if (m_configuredHost.length > 0) {
            [self checkServerReadiness];
        }

        // Periodic API polling timer (every 2.5 seconds)
        m_refreshTimer = [NSTimer scheduledTimerWithTimeInterval:2.5
                                                          target:self
                                                        selector:@selector(onTimerRefresh:)
                                                        userInfo:nil
                                                         repeats:YES];
    }
    return self;
}

// Back-compat wrapper: defaults to 127.0.0.1:8080 and KmsApiClient seed.
- (instancetype)initWithFrame:(NSRect)frameRect port:(uint16_t)port {
    uint16_t p = port > 0 ? port : 8080;
    return [self initWithFrame:frameRect host:@"127.0.0.1" port:p];
}

// Takeover helper: nil unless remote-control stream is active on a valid unlocked station.
- (NSString *)takeoverDeviceIdIfActive {
    if (!(m_isRemoteControlActive && m_focusModalActive)) return nil;
    if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return nil;
    const auto &st = m_stations[m_focusStationIndex];
    if (st.isLocked || st.deviceId.empty()) return nil;
    return [NSString stringWithUTF8String:st.deviceId.c_str()];
}

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (BOOL)becomeFirstResponder {
    return YES;
}

- (void)keyDown:(NSEvent *)event {
    NSString *devId = [self takeoverDeviceIdIfActive];
    if (devId) {
        unsigned short code = [event keyCode];
        if (code >= 1 && code <= 255) {
            MacKmsApiClient *client = [MacKmsApiClient sharedClient];
            NSDictionary *keyDown = @{@"kind": @"key", @"vk": @(code), @"state": @"down"};
            [client sendRemoteInput:devId payload:keyDown completion:^(BOOL success, NSString * _Nullable errorMessage) {
                (void)success; (void)errorMessage;
            }];
            NSString *chars = [event characters];
            if (chars && chars.length > 0) {
                NSString *capped = chars.length > 256 ? [chars substringToIndex:256] : chars;
                NSDictionary *textPayload = @{@"kind": @"text", @"text": capped};
                [client sendRemoteInput:devId payload:textPayload completion:^(BOOL success, NSString * _Nullable errorMessage) {
                    (void)success; (void)errorMessage;
                }];
            }
        }
        return; // Swallow during takeover.
    }
    [super keyDown:event];
}

- (void)keyUp:(NSEvent *)event {
    NSString *devId = [self takeoverDeviceIdIfActive];
    if (devId) {
        unsigned short code = [event keyCode];
        if (code >= 1 && code <= 255) {
            NSDictionary *keyUp = @{@"kind": @"key", @"vk": @(code), @"state": @"up"};
            [[MacKmsApiClient sharedClient] sendRemoteInput:devId payload:keyUp completion:^(BOOL success, NSString * _Nullable errorMessage) {
                (void)success; (void)errorMessage;
            }];
        }
        return; // Swallow during takeover.
    }
    [super keyUp:event];
}

- (void)flagsChanged:(NSEvent *)event {
    NSString *devId = [self takeoverDeviceIdIfActive];
    if (devId) {
        unsigned short code = [event keyCode];
        if (code >= 1 && code <= 255) {
            // Infer down/up for modifier keys from current modifier flags.
            NSEventModifierFlags flags = [event modifierFlags];
            NSString *state = @"down";
            switch (code) {
                case 54: case 55: // Command
                    state = (flags & NSEventModifierFlagCommand) ? @"down" : @"up";
                    break;
                case 58: case 61: // Option / Alt
                    state = (flags & NSEventModifierFlagOption) ? @"down" : @"up";
                    break;
                case 59: case 62: // Control
                    state = (flags & NSEventModifierFlagControl) ? @"down" : @"up";
                    break;
                case 56: case 60: // Shift
                    state = (flags & NSEventModifierFlagShift) ? @"down" : @"up";
                    break;
                case 57: // Caps Lock toggles
                    state = (flags & NSEventModifierFlagCapsLock) ? @"down" : @"up";
                    break;
                case 63: // Fn
                    state = (flags & NSEventModifierFlagFunction) ? @"down" : @"up";
                    break;
                default:
                    state = @"down";
                    break;
            }
            NSDictionary *modPayload = @{@"kind": @"key", @"vk": @(code), @"state": state};
            [[MacKmsApiClient sharedClient] sendRemoteInput:devId payload:modPayload completion:^(BOOL success, NSString * _Nullable errorMessage) {
                (void)success; (void)errorMessage;
            }];
        }
        return; // Swallow during takeover.
    }
    [super flagsChanged:event];
}

- (void)scrollWheel:(NSEvent *)event {
    NSString *devId = [self takeoverDeviceIdIfActive];
    if (devId) {
        CGFloat dx = [event scrollingDeltaX];
        CGFloat dy = [event scrollingDeltaY];
        if (dx != 0 || dy != 0) {
            NSDictionary *scroll = @{@"kind": @"scroll", @"dx": @((int)dx), @"dy": @((int)dy)};
            [[MacKmsApiClient sharedClient] sendRemoteInput:devId payload:scroll completion:^(BOOL success, NSString * _Nullable errorMessage) {
                (void)success; (void)errorMessage;
            }];
            return; // Swallow during takeover.
        }
    }
    [super scrollWheel:event];
}

- (void)dealloc {
    [m_refreshTimer invalidate];
    [super dealloc];
}

- (void)checkServerReadiness {
    if (m_isCheckingReadiness) return;
    if (!m_configuredHost || m_configuredHost.length == 0) {
        m_serverState = ServerConnectionState::Offline;
        m_loginErrorMessage = "No KMS Central Server configured. Click 'Campus Server Connection Settings' to set server endpoint.";
        [self updateControlsVisibility];
        [self setNeedsDisplay:YES];
        return;
    }
    m_isCheckingReadiness = YES;
    [[MacKmsApiClient sharedClient] checkHealth:^(BOOL online, NSDictionary * _Nullable healthData, NSString *statusString) {
        self->m_isCheckingReadiness = NO;
        BOOL requiresSetup = [healthData isKindOfClass:[NSDictionary class]] && [healthData[@"requiresSetup"] boolValue];
        self->m_requiresSetup = requiresSetup;
        if (online && ([statusString isEqualToString:@"ONLINE"] || [statusString isEqualToString:@"CONNECTED"])) {
            self->m_serverState = ServerConnectionState::Online;
            if (!self->m_isAuthenticated && requiresSetup) {
                self->m_loginErrorMessage = "First-run setup required: sign-in will open administrator setup.";
            } else if (!self->m_isAuthenticated) {
                self->m_loginErrorMessage.clear();
            }
            if (self->m_isAuthenticated) {
                [self refreshData];
            }
        } else if ([statusString isEqualToString:@"AUTHENTICATION ERROR"]) {
            self->m_serverState = ServerConnectionState::AuthError;
            self->m_loginErrorMessage = "Central server reported authentication error (invalid access credentials).";
        } else if ([statusString isEqualToString:@"SERVER ERROR"]) {
            self->m_serverState = ServerConnectionState::ServerError;
            self->m_loginErrorMessage = "KMS central server internal error (5xx).";
        } else {
            self->m_serverState = ServerConnectionState::Offline;
            if (self->m_isAuthenticated) {
                self->m_loginErrorMessage = "KMS server unavailable.";
            } else {
                self->m_loginErrorMessage = "KMS central server is offline or unreachable.";
            }
        }
        [self updateControlsVisibility];
        [self setNeedsDisplay:YES];
    }];
}

- (void)initLoginControls {
    self.emailField = [[NSTextField alloc] initWithFrame:NSZeroRect];
    [self.emailField setPlaceholderString:@"username@karunya.edu"];
    [self.emailField setFont:[NSFont systemFontOfSize:14]];
    [self.emailField setTarget:self];
    [self.emailField setAction:@selector(onLoginAction:)];
    [self.emailField setDelegate:self];
    [self.emailField setFocusRingType:NSFocusRingTypeNone];
    [self.emailField setBezelStyle:NSTextFieldSquareBezel];
    [self.emailField setWantsLayer:YES];
    self.emailField.layer.borderColor = [NSColorFromRGB(203, 213, 225) CGColor];
    self.emailField.layer.borderWidth = 1.0;
    self.emailField.layer.cornerRadius = 6.0;
    [self addSubview:self.emailField];

    self.passwordField = [[NSSecureTextField alloc] initWithFrame:NSZeroRect];
    [self.passwordField setPlaceholderString:@"••••••••••••"];
    [self.passwordField setFont:[NSFont systemFontOfSize:14]];
    [self.passwordField setTarget:self];
    [self.passwordField setAction:@selector(onLoginAction:)];
    [self.passwordField setDelegate:self];
    [self.passwordField setFocusRingType:NSFocusRingTypeNone];
    [self.passwordField setBezelStyle:NSTextFieldSquareBezel];
    [self.passwordField setWantsLayer:YES];
    self.passwordField.layer.borderColor = [NSColorFromRGB(203, 213, 225) CGColor];
    self.passwordField.layer.borderWidth = 1.0;
    self.passwordField.layer.cornerRadius = 6.0;
    [self addSubview:self.passwordField];

    self.signInButton = [[NSButton alloc] initWithFrame:NSZeroRect];
    [self.signInButton setTitle:@"Sign In to KMS"];
    [self.signInButton setBezelStyle:NSBezelStyleRegularSquare];
    [self.signInButton setTarget:self];
    [self.signInButton setAction:@selector(onLoginAction:)];
    [self.signInButton setFont:[NSFont boldSystemFontOfSize:14]];
    [self.signInButton setWantsLayer:YES];
    self.signInButton.layer.backgroundColor = [NSColorFromRGB(241, 245, 249) CGColor];
    self.signInButton.layer.borderColor = [NSColorFromRGB(203, 213, 225) CGColor];
    self.signInButton.layer.borderWidth = 1.0;
    self.signInButton.layer.cornerRadius = 6.0;
    [self addSubview:self.signInButton];

    self.settingsButton = [[NSButton alloc] initWithFrame:NSZeroRect];
    [self.settingsButton setTitle:@"⚙️ Campus Server Connection Settings"];
    [self.settingsButton setBezelStyle:NSBezelStyleRegularSquare];
    [self.settingsButton setTarget:self];
    [self.settingsButton setAction:@selector(onSettingsAction:)];
    [self.settingsButton setFont:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium]];
    [self.settingsButton setWantsLayer:YES];
    self.settingsButton.layer.backgroundColor = [NSColorFromRGB(241, 245, 249) CGColor];
    self.settingsButton.layer.borderColor = [NSColorFromRGB(203, 213, 225) CGColor];
    self.settingsButton.layer.borderWidth = 1.0;
    self.settingsButton.layer.cornerRadius = 6.0;
    [self addSubview:self.settingsButton];

    self.retryButton = [[NSButton alloc] initWithFrame:NSZeroRect];
    [self.retryButton setTitle:@"🔄 Retry Connection"];
    [self.retryButton setBezelStyle:NSBezelStyleRegularSquare];
    [self.retryButton setTarget:self];
    [self.retryButton setAction:@selector(onRetryAction:)];
    [self.retryButton setFont:[NSFont boldSystemFontOfSize:13]];
    [self.retryButton setWantsLayer:YES];
    self.retryButton.layer.backgroundColor = [NSColorFromRGB(37, 99, 235) CGColor];
    self.retryButton.layer.cornerRadius = 8.0;
    [self addSubview:self.retryButton];

    self.quitButton = [[NSButton alloc] initWithFrame:NSZeroRect];
    [self.quitButton setTitle:@"Quit Application"];
    [self.quitButton setBezelStyle:NSBezelStyleRegularSquare];
    [self.quitButton setTarget:self];
    [self.quitButton setAction:@selector(onQuitAction:)];
    [self.quitButton setFont:[NSFont systemFontOfSize:12]];
    [self.quitButton setWantsLayer:YES];
    self.quitButton.layer.backgroundColor = [NSColorFromRGB(241, 245, 249) CGColor];
    self.quitButton.layer.cornerRadius = 6.0;
    [self addSubview:self.quitButton];

    [self updateControlsVisibility];
}

- (void)onTimerRefresh:(NSTimer *)timer {
    (void)timer;
    if (m_isAuthenticated) {
        [self refreshData];
    } else {
        [self checkServerReadiness];
    }
    // Keep the server-side focus session alive while the modal is open; the
    // server reaper stops focus streams that see no console poll for 15s.
    if (m_focusModalActive && m_focusStationIndex >= 0 &&
        m_focusStationIndex < static_cast<int>(m_stations.size()) &&
        !m_stations[m_focusStationIndex].deviceId.empty()) {
        const std::string devId = m_stations[m_focusStationIndex].deviceId;
        std::thread([devId]() {
            (void)KmsApiClient::instance().recordFocusPoll(devId);
        }).detach();
    }
}

// -------------------------------------------------------------------------------------------------
// Authoritative API Data Synchronization
// -------------------------------------------------------------------------------------------------
- (void)refreshData {
    if (!m_isAuthenticated) return;

    MacKmsApiClient *client = [MacKmsApiClient sharedClient];

    // 1. Fetch Devices (authoritative device list, no fake workstations)
    [client fetchDevices:^(BOOL success, NSArray<NSDictionary *> * _Nullable devices, NSString * _Nullable errorMessage) {
        if (!success) {
            if ([errorMessage isEqualToString:@"Session expired. Please sign in again."]) {
                [self handleSessionExpired];
            }
            return;
        }

        self->m_stations.clear();
        if (devices) {
            for (NSDictionary *d in devices) {
                UiStationCard card;
                card.deviceId = nsToStdString(d[@"deviceId"]);
                card.hostname = nsToStdString(d[@"hostname"]);
                card.ipAddress = nsToStdString(d[@"currentIp"]);
                card.macAddress = nsToStdString(d[@"macAddress"]);
                card.osInfo = nsToStdString(d[@"os"], "Unknown");

                NSString *seat = d[@"assignedSeat"];
                if (seat && seat.length > 0) {
                    card.studentReg = [seat UTF8String];
                    card.studentName = [seat UTF8String];
                } else {
                    card.studentReg = "Unassigned";
                    card.studentName = "Unassigned";
                }

                NSString *status = d[@"status"];
                card.isOnline = [status isEqualToString:@"Online"] || [status isEqualToString:@"InSession"];
                card.isLocked = [status isEqualToString:@"Disabled"];
                card.handRaised = NO;

                self->m_stations.push_back(card);
                if (!card.deviceId.empty() && !card.ipAddress.empty()) {
                    kms::console::api::FrameRefreshManager::DirectEndpoint ep;
                    ep.host = card.ipAddress;
                    ep.port = kms::core::constants::getDirectStreamPort();
                    ep.mac = card.macAddress;
                    kms::console::api::FrameRefreshManager::instance().setDirectEndpoint(card.deviceId, ep);
                }
            }

            std::vector<std::string> gridDeviceIds;
            for (const auto& st : self->m_stations) {
                if (!st.deviceId.empty()) {
                    gridDeviceIds.push_back(st.deviceId);
                }
            }
            kms::console::api::FrameRefreshManager::instance().setGridDevices(gridDeviceIds);
        }
        [self setNeedsDisplay:YES];
    }];

    // 2. Role-specific API Queries
    if (m_userRole == kms::core::UserRole::Admin) {
        // Fetch Users
        [client fetchUsers:^(BOOL success, NSArray<NSDictionary *> * _Nullable users, NSString * _Nullable errorMessage) {
            (void)errorMessage;
            if (!success) return;
            self->m_adminUsers.clear();
            if (users) {
                for (NSDictionary *u in users) {
                    UiUserRecord rec;
                    rec.userId = nsToStdString(u[@"userId"]);
                    rec.email = nsToStdString(u[@"email"]);
                    rec.fullName = nsToStdString(u[@"fullName"]);
                    rec.role = nsToStdString(u[@"role"]);
                    rec.department = nsToStdString(u[@"department"]);
                    rec.registrationNumber = nsToStdString(u[@"registrationNumber"]);
                    rec.employeeId = nsToStdString(u[@"employeeId"]);
                    rec.courseCoordinator = nsToStdString(u[@"courseCoordinator"]);
                    rec.assignedClassName = nsToStdString(u[@"assignedClassName"]);
                    rec.macAddress = nsToStdString(u[@"macAddress"]);
                    rec.ipOrHostname = nsToStdString(u[@"ipOrHostname"]);
                    rec.isActive = [u[@"isActive"] boolValue];
                    self->m_adminUsers.push_back(rec);
                }
            }
            [self setNeedsDisplay:YES];
        }];

        // Fetch Classes
        [client fetchClasses:^(BOOL success, NSArray<NSDictionary *> * _Nullable classes, NSString * _Nullable errorMessage) {
            (void)success;
            (void)errorMessage;
            if (!success) return;
            self->m_adminClasses.clear();
            if (classes) {
                for (NSDictionary *c in classes) {
                    UiClassRecord rec;
                    rec.classId = nsToStdString(c[@"classId"]);
                    rec.courseCode = nsToStdString(c[@"courseCode"]);
                    rec.courseName = nsToStdString(c[@"courseName"]);
                    rec.section = nsToStdString(c[@"section"], "Section A");
                    rec.labRoom = nsToStdString(c[@"labRoom"]);
                    rec.scheduleTiming = c[@"timing"] ? nsToStdString(c[@"timing"]) : nsToStdString(c[@"scheduleTiming"]);
                    rec.assignedFacultyEmail = nsToStdString(c[@"assignedFacultyEmail"]);
                    rec.assignedFacultyName = nsToStdString(c[@"assignedFacultyName"]);
                    rec.studentCount = [c[@"studentCount"] intValue];
                    self->m_adminClasses.push_back(rec);
                }
            }
            [self setNeedsDisplay:YES];
        }];

        // Fetch Audit Logs
        [client fetchAuditLogs:^(BOOL success, NSArray<NSDictionary *> * _Nullable logs, NSString * _Nullable errorMessage) {
            (void)errorMessage;
            if (!success) return;
            self->m_auditEvents.clear();
            if (logs) {
                for (NSDictionary *l in logs) {
                    UiAuditEvent ev;
                    ev.eventId = nsToStdString(l[@"eventId"]);
                    ev.timestamp = nsToStdString(l[@"timestamp"]);
                    ev.actorId = nsToStdString(l[@"actorId"]);
                    ev.actorRole = nsToStdString(l[@"actorRole"]);
                    ev.action = nsToStdString(l[@"action"]);
                    ev.outcome = nsToStdString(l[@"outcome"]);
                    ev.detailsJson = nsToStdString(l[@"detailsJson"], "{}");
                    ev.ipAddress = nsToStdString(l[@"ipAddress"]);
                    self->m_auditEvents.push_back(ev);
                }
            }
            [self setNeedsDisplay:YES];
        }];
    } else if (m_userRole == kms::core::UserRole::Faculty) {
        // Fetch Faculty Classes & Active Session (prefer the class assigned to
        // this faculty; fall back to the first — server already scopes the list).
        [client fetchClasses:^(BOOL success, NSArray<NSDictionary *> * _Nullable classes, NSString * _Nullable errorMessage) {
            (void)success;
            (void)errorMessage;
            self->m_facultyClasses.clear();
            if (classes) {
                for (NSDictionary *c in classes) {
                    UiClassRecord rec;
                    rec.classId = nsToStdString(c[@"classId"]);
                    rec.courseCode = nsToStdString(c[@"courseCode"]);
                    rec.courseName = nsToStdString(c[@"courseName"]);
                    rec.section = nsToStdString(c[@"section"], "Section A");
                    rec.labRoom = nsToStdString(c[@"labRoom"]);
                    rec.scheduleTiming = c[@"timing"] ? nsToStdString(c[@"timing"]) : nsToStdString(c[@"scheduleTiming"]);
                    rec.assignedFacultyEmail = nsToStdString(c[@"assignedFacultyEmail"]);
                    rec.assignedFacultyName = nsToStdString(c[@"assignedFacultyName"]);
                    self->m_facultyClasses.push_back(rec);
                }
            }
            const UiClassRecord *own = nullptr;
            for (const auto &c : self->m_facultyClasses) {
                if (!c.assignedFacultyEmail.empty() &&
                    [[[NSString stringWithUTF8String:c.assignedFacultyEmail.c_str()] lowercaseString] isEqualToString:
                     [[NSString stringWithUTF8String:self->m_authEmail.c_str()] lowercaseString]]) {
                    own = &c;
                    break;
                }
            }
            if (!own && !self->m_facultyClasses.empty()) {
                own = &self->m_facultyClasses.front();
            }
            if (!own) {
                self->m_activeCourseCode = "No active laboratory session.";
                self->m_activeCourseName.clear();
                self->m_activeSection.clear();
                self->m_activeTiming.clear();
                self->m_activeRoom.clear();
                self->m_activeFacultyName.clear();
                self->m_activeFacultyEmail.clear();
            } else {
                self->m_activeCourseCode = own->courseCode;
                self->m_activeCourseName = own->courseName;
                self->m_activeSection = own->section;
                self->m_activeTiming = own->scheduleTiming;
                self->m_activeRoom = own->labRoom;
                self->m_activeFacultyName = own->assignedFacultyName.empty() ? self->m_authFullName : own->assignedFacultyName;
                self->m_activeFacultyEmail = own->assignedFacultyEmail.empty() ? self->m_authEmail : own->assignedFacultyEmail;
            }

            // Faculty-scoped roster: students per own class. (GET /users is
            // Admin-only and always comes back empty for faculty.)
            self->m_facultyRoster.clear();
            if (!self->m_facultyClasses.empty()) {
                __block NSUInteger pending = self->m_facultyClasses.size();
                for (const auto &cls : self->m_facultyClasses) {
                    UiClassRecord clsCopy = cls;
                    NSString *cid = [NSString stringWithUTF8String:clsCopy.classId.c_str()];
                    std::string clsLabel = clsCopy.courseCode + " (" + clsCopy.section + ")";
                    [client getClassStudents:cid completion:^(BOOL ok, NSArray<NSDictionary *> * _Nullable students, NSString * _Nullable errMsg) {
                        (void)errMsg;
                        if (ok && students) {
                            for (NSDictionary *u in students) {
                                std::string uid = nsToStdString(u[@"userId"]);
                                BOOL seen = NO;
                                for (const auto &ex : self->m_facultyRoster) {
                                    if (ex.userId == uid) { seen = YES; break; }
                                }
                                if (seen) continue;
                                UiUserRecord rec;
                                rec.userId = uid;
                                rec.email = nsToStdString(u[@"email"]);
                                rec.fullName = nsToStdString(u[@"fullName"]);
                                rec.role = "Student";
                                rec.department = nsToStdString(u[@"department"]);
                                rec.registrationNumber = nsToStdString(u[@"registrationNumber"]);
                                rec.macAddress = nsToStdString(u[@"macAddress"]);
                                rec.ipOrHostname = nsToStdString(u[@"ipOrHostname"]);
                                rec.assignedClassName = clsLabel;
                                rec.isActive = [u[@"isActive"] boolValue];
                                self->m_facultyRoster.push_back(rec);
                            }
                        }
                        if (--pending == 0) {
                            [self setNeedsDisplay:YES];
                        }
                    }];
                }
            }
            [self setNeedsDisplay:YES];
        }];
    } else if (m_userRole == kms::core::UserRole::Student) {
        // Fetch Student Active Session from Server
        [client fetchStudentActiveSession:^(BOOL success, NSDictionary * _Nullable sessionInfo, NSString * _Nullable errorMessage) {
            (void)errorMessage;
            if (success && sessionInfo && [sessionInfo[@"active"] boolValue]) {
                self->m_studentHasActiveSession = YES;
                self->m_activeCourseCode = nsToStdString(sessionInfo[@"courseCode"]);
                self->m_activeCourseName = nsToStdString(sessionInfo[@"courseName"]);
                self->m_activeSection = nsToStdString(sessionInfo[@"section"], "Section A");
                self->m_activeTiming = nsToStdString(sessionInfo[@"timing"], "Active Session");
                self->m_activeRoom = nsToStdString(sessionInfo[@"labRoom"]);
                self->m_activeFacultyName = nsToStdString(sessionInfo[@"facultyName"], "Faculty Instructor");
            } else {
                self->m_studentHasActiveSession = NO;
                self->m_activeCourseCode = "No active laboratory session.";
                self->m_activeCourseName.clear();
                self->m_activeSection.clear();
                self->m_activeTiming.clear();
                self->m_activeRoom.clear();
                self->m_activeFacultyName.clear();
            }
            [self setNeedsDisplay:YES];
        }];
    }
}

- (void)handleSessionExpired {
    // Phase 4: wipe cached role data so no stale screen survives expiry.
    m_isAuthenticated = NO;
    m_userRole = kms::core::UserRole::Unknown;
    m_authEmail.clear();
    m_authFullName.clear();
    m_authRoleString.clear();
    m_loginErrorMessage = "Session expired. Please sign in again.";
    m_loginInProgress = NO;
    m_focusModalActive = NO;
    m_isRemoteControlActive = NO;
    m_stations.clear();
    m_adminUsers.clear();
    m_adminClasses.clear();
    m_auditEvents.clear();
    m_facultyClasses.clear();
    m_facultyRoster.clear();
    m_activeAdminTab = AdminTab::FacultyData;
    m_activeFacultyTab = FacultyTab::LiveGrid;
    m_activeStudentTab = StudentTab::ActiveSession;
    [[MacKmsApiClient sharedClient] clearAuth];
    [self.passwordField setStringValue:@""];
    [self.signInButton setEnabled:YES];
    [self.signInButton setTitle:@"Sign In to KMS"];
    [self updateControlsVisibility];
    [self setNeedsDisplay:YES];
}

- (void)resizeSubviewsWithOldSize:(NSSize)oldSize {
    [super resizeSubviewsWithOldSize:oldSize];
    [self layoutLoginControls];
}

- (void)layoutLoginControls {
    CGFloat w = self.bounds.size.width;
    CGFloat h = self.bounds.size.height;
    CGFloat cardW = 460;
    CGFloat cardH = m_loginErrorMessage.empty() ? 336 : 410;
    CGFloat cardX = (w - cardW) / 2.0;
    CGFloat cardY = (h - cardH) / 2.0 + 10;

    [self.emailField setFrame:NSMakeRect(cardX + 35, cardY + 95, cardW - 70, 32)];
    [self.passwordField setFrame:NSMakeRect(cardX + 35, cardY + 155, cardW - 70, 32)];
    [self.signInButton setFrame:NSMakeRect(cardX + 35, cardY + 205, cardW - 70, 38)];
    [self.settingsButton setFrame:NSMakeRect(cardX + 35, cardY + 284, cardW - 70, 32)];
}

- (void)updateControlsVisibility {
    if (m_isAuthenticated) {
        [self.emailField setHidden:YES];
        [self.passwordField setHidden:YES];
        [self.signInButton setHidden:YES];
        [self.settingsButton setHidden:YES];
        [self.retryButton setHidden:YES];
        [self.quitButton setHidden:YES];
    } else {
        [self.emailField setHidden:NO];
        [self.passwordField setHidden:NO];
        [self.signInButton setHidden:NO];
        [self.settingsButton setHidden:NO];
        [self.retryButton setHidden:YES];
        [self.quitButton setHidden:YES];
        [self layoutLoginControls];
    }
}

- (void)onLoginAction:(id)sender {
    (void)sender;
    [self performLogin];
}

- (void)onRetryAction:(id)sender {
    (void)sender;
    m_serverState = ServerConnectionState::Connecting;
    [self updateControlsVisibility];
    [self setNeedsDisplay:YES];
    [self checkServerReadiness];
}

- (void)onQuitAction:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

- (void)onSettingsAction:(id)sender {
    (void)sender;
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"KMS Server Connection Settings"];
    [alert setInformativeText:@"Configure target KMS Server Host and Port:"];
    [alert addButtonWithTitle:@"Save & Connect"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 360, 140)];

    NSTextField *lblHost = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 110, 100, 20)];
    [lblHost setStringValue:@"Server Host:"];
    [lblHost setBezeled:NO];
    [lblHost setDrawsBackground:NO];
    [lblHost setEditable:NO];
    [lblHost setSelectable:NO];
    [lblHost setFont:[NSFont boldSystemFontOfSize:12]];
    [acc addSubview:lblHost];

    NSTextField *hostField = [[NSTextField alloc] initWithFrame:NSMakeRect(105, 108, 255, 24)];
    [hostField setStringValue:m_configuredHost ? m_configuredHost : @"127.0.0.1"];
    [acc addSubview:hostField];

    NSTextField *lblPort = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 75, 100, 20)];
    [lblPort setStringValue:@"Server Port:"];
    [lblPort setBezeled:NO];
    [lblPort setDrawsBackground:NO];
    [lblPort setEditable:NO];
    [lblPort setSelectable:NO];
    [lblPort setFont:[NSFont boldSystemFontOfSize:12]];
    [acc addSubview:lblPort];

    NSTextField *portField = [[NSTextField alloc] initWithFrame:NSMakeRect(105, 73, 255, 24)];
    [portField setStringValue:[NSString stringWithFormat:@"%u", m_configuredPort]];
    [acc addSubview:portField];

    NSTextField *statusLabel = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 40, 360, 24)];
    [statusLabel setStringValue:@"Status: Idle. Click 'Test Connection' to verify."];
    [statusLabel setBezeled:NO];
    [statusLabel setDrawsBackground:NO];
    [statusLabel setEditable:NO];
    [statusLabel setSelectable:NO];
    [statusLabel setFont:[NSFont systemFontOfSize:12]];
    [statusLabel setTextColor:NSColorFromRGB(100, 116, 139)];
    [acc addSubview:statusLabel];

    NSButton *testBtn = [[NSButton alloc] initWithFrame:NSMakeRect(0, 5, 160, 28)];
    [testBtn setTitle:@"Test Connection"];
    [testBtn setBezelStyle:NSBezelStyleRounded];
    [acc addSubview:testBtn];

    [testBtn setTarget:self];
    // Attach block action to test button
    [testBtn setAction:@selector(onTestConnClicked:)];

    objc_setAssociatedObject(self, "testHostField", hostField, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, "testPortField", portField, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(self, "testStatusLabel", statusLabel, OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *newHost = [[hostField stringValue] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        int newPort = [portField intValue];
        if (newHost.length > 0 && newPort > 0 && newPort <= 65535) {
            m_configuredHost = [newHost copy];
            m_configuredPort = static_cast<uint16_t>(newPort);
            [[MacKmsApiClient sharedClient] updateServerHost:m_configuredHost port:m_configuredPort];
            m_serverState = ServerConnectionState::Connecting;
            [self updateControlsVisibility];
            [self setNeedsDisplay:YES];
            [self checkServerReadiness];
        }
    }
}

- (void)onTestConnClicked:(id)sender {
    (void)sender;
    NSTextField *hostField = (NSTextField *)objc_getAssociatedObject(self, "testHostField");
    NSTextField *portField = (NSTextField *)objc_getAssociatedObject(self, "testPortField");
    NSTextField *statusLabel = (NSTextField *)objc_getAssociatedObject(self, "testStatusLabel");

    NSString *host = [[hostField stringValue] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    int port = [portField intValue];

    [statusLabel setStringValue:@"Testing health connection..."];
    [statusLabel setTextColor:NSColorFromRGB(37, 99, 235)];

    [[MacKmsApiClient sharedClient] checkHealthWithHost:host port:(port > 0 ? port : 8080) completion:^(BOOL online, NSDictionary * _Nullable healthData, NSString *statusString) {
        (void)healthData;
        if (online && [statusString isEqualToString:@"CONNECTED"]) {
            [statusLabel setStringValue:@"● CONNECTED (KMS Health Endpoint Active)"];
            [statusLabel setTextColor:NSColorFromRGB(16, 185, 129)];
        } else if ([statusString isEqualToString:@"TIMEOUT"]) {
            [statusLabel setStringValue:@"● TIMEOUT (Server did not respond in time)"];
            [statusLabel setTextColor:NSColorFromRGB(220, 38, 38)];
        } else if ([statusString isEqualToString:@"UNREACHABLE"]) {
            [statusLabel setStringValue:@"● UNREACHABLE (Connection Refused)"];
            [statusLabel setTextColor:NSColorFromRGB(220, 38, 38)];
        } else {
            [statusLabel setStringValue:[NSString stringWithFormat:@"● %@", statusString]];
            [statusLabel setTextColor:NSColorFromRGB(220, 38, 38)];
        }
    }];
}

// -------------------------------------------------------------------------------------------------
// Real Server-Authoritative Login Execution
// -------------------------------------------------------------------------------------------------
- (void)performLogin {
    NSString *email = [[self.emailField stringValue] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    NSString *pass = [self.passwordField stringValue];

    if (email.length == 0 || pass.length == 0) {
        m_loginErrorMessage = "Please enter both Karunya Mail Address and Password.";
        [self layoutLoginControls];
        [self setNeedsDisplay:YES];
        return;
    }
    // Phase 4: prevent duplicate login requests; loading state stays until
    // the server answers (success is never shown before authentication).
    if (m_loginInProgress) {
        m_loginErrorMessage = "Sign-in already in progress — please wait.";
        [self setNeedsDisplay:YES];
        return;
    }
    m_loginInProgress = YES;
    [self.signInButton setEnabled:NO];
    [self.signInButton setTitle:@"Authenticating..."];
    // Phase 4: requiresSetup opens the explicit setup sheet — ordinary login
    // never creates the administrator as a side effect.
    [[MacKmsApiClient sharedClient] checkHealth:^(BOOL online, NSDictionary *healthData, NSString *statusString) {
        (void)online; (void)statusString;
        BOOL requiresSetup = [healthData isKindOfClass:[NSDictionary class]] && [healthData[@"requiresSetup"] boolValue];
        self->m_requiresSetup = requiresSetup;
        if (!requiresSetup) {
            [self continueMacLoginWithEmail:email password:pass];
            return;
        }
        self->m_loginInProgress = NO;
        [self.signInButton setEnabled:YES];
        [self.signInButton setTitle:@"Sign In to KMS"];
        self->m_loginErrorMessage = "First-run setup required: create the initial administrator account.";
        [self layoutLoginControls];
        [self setNeedsDisplay:YES];
        [self promptFirstRunSetupWithEmail:email];
    }];
}

// Phase 4: explicit first-run setup sheet with validation and clear errors.
// Repeat setup is locked server-side (403); the message is surfaced as-is.
- (void)promptFirstRunSetupWithEmail:(NSString *)email {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"First-Run Setup — Create Initial Administrator"];
    [alert setInformativeText:@"The server reports no administrator exists. Fill all fields (password: min 8 chars, letters + digits)."];
    [alert addButtonWithTitle:@"Create Administrator"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 340, 170)];
    NSTextField *nameField = [[NSTextField alloc] initWithFrame:NSMakeRect(120, 136, 220, 24)];
    [nameField setPlaceholderString:@"System Administrator"];
    NSTextField *mailField = [[NSTextField alloc] initWithFrame:NSMakeRect(120, 104, 220, 24)];
    [mailField setStringValue:email ? email : @""];
    NSSecureTextField *passField = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(120, 72, 220, 24)];
    NSSecureTextField *confirmField = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(120, 40, 220, 24)];
    NSArray *labels = @[@"Display Name:", @"Admin Email:", @"Password:", @"Confirm:"];
    for (int i = 0; i < 4; i++) {
        NSTextField *lbl = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 136 - i * 32, 115, 22)];
        [lbl setStringValue:labels[i]];
        [lbl setBezeled:NO]; [lbl setDrawsBackground:NO]; [lbl setEditable:NO]; [lbl setSelectable:NO];
        [lbl setFont:[NSFont systemFontOfSize:12]];
        [acc addSubview:lbl];
    }
    [acc addSubview:nameField]; [acc addSubview:mailField];
    [acc addSubview:passField]; [acc addSubview:confirmField];
    [alert setAccessoryView:acc];

    NSModalResponse resp = [alert runModal];
    if (resp != NSAlertFirstButtonReturn) {
        [self setNeedsDisplay:YES];
        return;
    }
    NSString *name = [[nameField stringValue] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    NSString *mail = [[mailField stringValue] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    NSString *pw = [passField stringValue];
    NSString *cf = [confirmField stringValue];
    NSString *validation = nil;
    if (name.length == 0) validation = @"Please enter the administrator display name.";
    else if ([mail rangeOfString:@"@"].location == NSNotFound || [mail rangeOfString:@"."].location == NSNotFound) validation = @"Please enter a valid administrator email address.";
    else if (pw.length < 8) validation = @"Administrator password must be at least 8 characters long.";
    else if (![pw isEqualToString:cf]) validation = @"Administrator passwords do not match.";
    if (validation) {
        self->m_loginErrorMessage = [validation UTF8String];
        [self setNeedsDisplay:YES];
        return;
    }
    [self.signInButton setEnabled:NO];
    [self.signInButton setTitle:@"Creating..."];
    [[MacKmsApiClient sharedClient] setupAdminWithEmail:mail password:pw fullName:name completion:^(BOOL sOK, NSString * _Nullable sErr, NSInteger sCode) {
        (void)sCode;
        [self.signInButton setEnabled:YES];
        [self.signInButton setTitle:@"Sign In to KMS"];
        if (!sOK) {
            NSString *msg = (sErr && sErr.length > 0) ? sErr : @"First-run setup failed.";
            if ([msg rangeOfString:@"already" options:NSCaseInsensitiveSearch].location != NSNotFound ||
                [msg rangeOfString:@"locked" options:NSCaseInsensitiveSearch].location != NSNotFound) {
                self->m_loginErrorMessage = "Setup already completed. Please sign in with the administrator account.";
                self->m_requiresSetup = NO;
            } else {
                self->m_loginErrorMessage = [msg UTF8String];
            }
            [self layoutLoginControls];
            [self setNeedsDisplay:YES];
        } else {
            return;
        }
        self->m_requiresSetup = NO;
        self->m_loginErrorMessage = "Administrator created. Please sign in.";
        [self.emailField setStringValue:mail];
        [self.passwordField setStringValue:@""];
        [self layoutLoginControls];
        [self setNeedsDisplay:YES];
    }];
}

- (void)continueMacLoginWithEmail:(NSString *)email password:(NSString *)pass {

    [[MacKmsApiClient sharedClient] loginWithEmail:email password:pass completion:^(BOOL success, NSDictionary * _Nullable userRecord, NSString * _Nullable errorMessage, NSInteger statusCode) {
        if (!success || !userRecord) {
            self->m_loginInProgress = NO;
            [self.signInButton setEnabled:YES];
            [self.signInButton setTitle:@"Sign In to KMS"];
            if (statusCode == 401 || statusCode == 403) {
                self->m_serverState = ServerConnectionState::AuthError;
                self->m_loginErrorMessage = "Invalid Karunya Mail Address or Password.";
            } else if (statusCode >= 500 && statusCode < 600) {
                self->m_serverState = ServerConnectionState::ServerError;
                self->m_loginErrorMessage = "KMS central server internal error.";
            } else if (statusCode <= 0) {
                self->m_serverState = ServerConnectionState::Offline;
                self->m_loginErrorMessage = "KMS central server is offline or unreachable.";
            } else if (errorMessage && errorMessage.length > 0) {
                self->m_loginErrorMessage = [errorMessage UTF8String];
            } else {
                self->m_loginErrorMessage = "Invalid Karunya Mail Address or Password.";
            }
            [self layoutLoginControls];
            [self setNeedsDisplay:YES];
            return;
        }
        // Phase 4: refresh authoritative user/session data (/auth/me
        // equivalent) before showing success — the login payload alone is not
        // trusted for role/profile display.
        [[MacKmsApiClient sharedClient] fetchCurrentUser:^(BOOL meOK, NSDictionary * _Nullable meRecord, NSString * _Nullable meError, NSInteger meCode) {
            (void)meError;
            self->m_loginInProgress = NO;
            [self.signInButton setEnabled:YES];
            [self.signInButton setTitle:@"Sign In to KMS"];
            NSDictionary *authoritative = (meOK && meRecord) ? meRecord : userRecord;
            if (!meOK && meCode == 401) {
                self->m_loginErrorMessage = "Session expired immediately after login. Please sign in again.";
                [[MacKmsApiClient sharedClient] clearAuth];
                [self layoutLoginControls];
                [self setNeedsDisplay:YES];
                return;
            }
            [self applyMacLoginRecord:authoritative fallbackEmail:email];
        }];
    }];
}

- (void)promptForcedPasswordChangeModalForEmail:(NSString *)email currentPassword:(NSString *)currentPassword record:(NSDictionary *)userRecord {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Password Change Required"];
    [alert setInformativeText:@"This account requires an initial password change before accessing KMS."];
    [alert addButtonWithTitle:@"Update Password"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 340, 115)];

    NSSecureTextField *oldPwd = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 80, 340, 24)];
    [oldPwd setPlaceholderString:@"Current / Temporary Password"];
    if (currentPassword && currentPassword.length > 0) {
        [oldPwd setStringValue:currentPassword];
    }

    NSSecureTextField *newPwd = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 45, 340, 24)];
    [newPwd setPlaceholderString:@"New Password (min 6 characters)"];

    NSSecureTextField *confPwd = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 10, 340, 24)];
    [confPwd setPlaceholderString:@"Confirm New Password"];

    [acc addSubview:oldPwd];
    [acc addSubview:newPwd];
    [acc addSubview:confPwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] != NSAlertFirstButtonReturn) {
        // User cancelled or dismissed: fail-close and log out
        self->m_loginErrorMessage = "Password change is required before using KMS. Please log in and update your password.";
        [[MacKmsApiClient sharedClient] clearAuth];
        self->m_isAuthenticated = NO;
        [self.passwordField setStringValue:@""];
        [self updateControlsVisibility];
        [self setNeedsDisplay:YES];
        return;
    }

    NSString *sOld = [oldPwd stringValue];
    NSString *sNew = [newPwd stringValue];
    NSString *sConf = [confPwd stringValue];

    if (![sNew isEqualToString:sConf]) {
        NSAlert *err = [[NSAlert alloc] init];
        [err setMessageText:@"Password Mismatch"];
        [err setInformativeText:@"The new password and confirm password do not match."];
        [err runModal];
        [self promptForcedPasswordChangeModalForEmail:email currentPassword:currentPassword record:userRecord];
        return;
    }

    if (sNew.length < 6) {
        NSAlert *err = [[NSAlert alloc] init];
        [err setMessageText:@"Password Too Short"];
        [err setInformativeText:@"New password must be at least 6 characters long."];
        [err runModal];
        [self promptForcedPasswordChangeModalForEmail:email currentPassword:currentPassword record:userRecord];
        return;
    }

    [[MacKmsApiClient sharedClient] changePasswordOld:sOld new:sNew completion:^(BOOL success, NSString * _Nullable errorMessage) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (success) {
                NSAlert *ok = [[NSAlert alloc] init];
                [ok setMessageText:@"Password Successfully Changed"];
                [ok setInformativeText:@"Your permanent password has been set. Signing in with new credentials..."];
                [ok runModal];

                [self.passwordField setStringValue:sNew];
                [self continueMacLoginWithEmail:email password:sNew];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Change Password"];
                [err setInformativeText:errorMessage ? errorMessage : @"Current password was incorrect or did not meet complexity requirements."];
                [err runModal];

                self->m_loginErrorMessage = "Password change failed. Please sign in again and update your password.";
                [[MacKmsApiClient sharedClient] clearAuth];
                self->m_isAuthenticated = NO;
                [self.passwordField setStringValue:@""];
                [self updateControlsVisibility];
                [self setNeedsDisplay:YES];
            }
        });
    }];
}

// Phase 4: single place where post-authentication state is established — only
// ever called with a server-authenticated record.
- (void)applyMacLoginRecord:(NSDictionary *)userRecord fallbackEmail:(NSString *)email {
    if (!userRecord) {
        self->m_loginErrorMessage = "Invalid Karunya Mail Address or Password.";
        [self layoutLoginControls];
        [self setNeedsDisplay:YES];
        return;
    }

    NSNumber *mcp = userRecord[@"mustChangePassword"];
    if (mcp && [mcp boolValue]) {
        NSString *currentPass = [self.passwordField stringValue];
        [self promptForcedPasswordChangeModalForEmail:email currentPassword:currentPass record:userRecord];
        return;
    }

    // Only reached with a server-authenticated record.
    self->m_isAuthenticated = YES;
    NSString *em = userRecord[@"email"];
    self->m_authEmail = (em && [em isKindOfClass:[NSString class]]) ? [em UTF8String] : [email UTF8String];
    NSString *fn = userRecord[@"fullName"];
    self->m_authFullName = (fn && [fn isKindOfClass:[NSString class]]) ? [fn UTF8String] : self->m_authEmail;
    NSString *rl = userRecord[@"role"];
    std::string roleStr = (rl && [rl isKindOfClass:[NSString class]]) ? [rl UTF8String] : "Unknown";
    self->m_authRoleString = roleStr;
    if (roleStr == "Admin") {
        self->m_userRole = kms::core::UserRole::Admin;
        self->m_activeAdminTab = AdminTab::FacultyData;
    } else if (roleStr == "Faculty") {
        self->m_userRole = kms::core::UserRole::Faculty;
        self->m_activeFacultyTab = FacultyTab::LiveGrid;
    } else if (roleStr == "Student") {
        self->m_userRole = kms::core::UserRole::Student;
        self->m_activeStudentTab = StudentTab::ActiveSession;
    } else {
        self->m_userRole = kms::core::UserRole::Unknown;
        self->m_loginErrorMessage = "Your account has no supported KMS role.";
        [[MacKmsApiClient sharedClient] clearAuth];
        self->m_isAuthenticated = NO;
        [self updateControlsVisibility];
        [self setNeedsDisplay:YES];
        return;
    }

    [self.passwordField setStringValue:@""];
    self->m_loginErrorMessage.clear();
    [self updateControlsVisibility];
    [self refreshData];
    [self setNeedsDisplay:YES];
}

- (void)performLogout {
    [[MacKmsApiClient sharedClient] logout:^(BOOL success) {
        (void)success;
    }];

    // Phase 4: clear all sensitive in-memory state (cached role data, tabs,
    // session strings) so stale screens cannot remain accessible.
    m_isAuthenticated = NO;
    m_userRole = kms::core::UserRole::Unknown;
    m_authEmail.clear();
    m_authFullName.clear();
    m_authRoleString.clear();
    m_loginErrorMessage.clear();
    m_loginInProgress = NO;
    m_requiresSetup = NO;
    m_focusModalActive = NO;
    m_isRemoteControlActive = NO;
    m_studentHandRaised = NO;
    m_studentHasActiveSession = NO;
    m_stations.clear();
    m_adminUsers.clear();
    m_adminClasses.clear();
    m_auditEvents.clear();
    m_facultyClasses.clear();
    m_facultyRoster.clear();
    m_activeCourseCode.clear();
    m_activeCourseName.clear();
    m_activeSection.clear();
    m_activeTiming.clear();
    m_activeRoom.clear();
    m_activeFacultyName.clear();
    m_activeFacultyEmail.clear();
    m_activeAdminTab = AdminTab::FacultyData;
    m_activeFacultyTab = FacultyTab::LiveGrid;
    m_activeStudentTab = StudentTab::ActiveSession;

    [self.passwordField setStringValue:@""];
    [self.signInButton setEnabled:YES];
    [self.signInButton setTitle:@"Sign In to KMS"];
    [self updateControlsVisibility];
    [self setNeedsDisplay:YES];
}

// -------------------------------------------------------------------------------------------------
// Rendering Routine
// -------------------------------------------------------------------------------------------------
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    CGFloat width = self.bounds.size.width;
    CGFloat height = self.bounds.size.height;

    // Background Canvas
    [NSColorFromRGB(248, 250, 252) setFill];
    NSRectFill(self.bounds);

    if (!m_isAuthenticated) {
        [self renderLoginScreen:width height:height];
        return;
    }

    [self renderTopNav:width];
    [self renderSubNav:width];
    [self renderStatusBar:width height:height];

    // Main Content Area
    if (m_userRole == kms::core::UserRole::Admin) {
        [self renderAdminDashboard:width height:height];
    } else if (m_userRole == kms::core::UserRole::Faculty) {
        [self renderFacultyDashboard:width height:height];
    } else if (m_userRole == kms::core::UserRole::Student) {
        [self renderStudentDashboard:width height:height];
    }

    // Modal Overlays
    if (m_focusModalActive) {
        [self renderFocusModal:width height:height];
    }
}

// -------------------------------------------------------------------------------------------------
// Login Screen Rendering
// -------------------------------------------------------------------------------------------------
- (void)renderLoginScreen:(CGFloat)width height:(CGFloat)height {
    // 1. Top Brand Banner
    NSRect bannerRc = NSMakeRect(0, 0, width, 120);
    drawRoundedCard(bannerRc, 0, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    // Karunya Logo Badge
    NSRect logoRc = NSMakeRect(40, 24, 64, 64);
    if (m_logoImage) {
        [m_logoImage drawInRect:logoRc fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:YES hints:nil];
    } else {
        drawRoundedCard(logoRc, 16, NSColorFromRGB(13, 82, 156), nil, 0);
        drawText(@"KMS", logoRc, [NSFont boldSystemFontOfSize:20], [NSColor whiteColor], NSTextAlignmentCenter);
    }

    // University Badge Pill
    NSRect uniBadgeRc = NSMakeRect(120, 20, 380, 22);
    drawPill(uniBadgeRc, @"🏛️ KARUNYA INSTITUTE OF TECHNOLOGY _SCIENCES", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont systemFontOfSize:11 weight:NSFontWeightSemibold]);

    // Brand Title
    NSRect titleRc = NSMakeRect(120, 46, width - 140, 36);
    drawText(@"KARUNYA MONITORING SYSTEM (KMS)", titleRc, [NSFont boldSystemFontOfSize:22], NSColorFromRGB(15, 23, 42), NSTextAlignmentLeft);

    // Subtitle
    NSRect subRc = NSMakeRect(120, 84, width - 140, 24);
    drawText(@"Department of Computer Science _Engineering — Enterprise Laboratory Platform", subRc, [NSFont systemFontOfSize:14], NSColorFromRGB(100, 116, 139), NSTextAlignmentLeft);

    // 2. Centered Floating Card
    CGFloat cardW = 460;
    CGFloat cardH = m_loginErrorMessage.empty() ? 336 : 410;
    CGFloat cardX = (width - cardW) / 2.0;
    CGFloat cardY = (height - cardH) / 2.0 + 10;
    NSRect cardRc = NSMakeRect(cardX, cardY, cardW, cardH);
    drawRoundedCard(cardRc, 16, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    // Normal Ready Login Card Header
    NSRect lockBadgeRc = NSMakeRect(cardX + 35, cardY + 20, 36, 36);
    drawPill(lockBadgeRc, @"🔒", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont systemFontOfSize:16]);

    drawText(@"Sign In to Workspace", NSMakeRect(cardX + 80, cardY + 18, cardW - 100, 22), [NSFont boldSystemFontOfSize:17], NSColorFromRGB(15, 23, 42), NSTextAlignmentLeft);
    drawText(@"Karunya Campus Multi-System Platform", NSMakeRect(cardX + 80, cardY + 40, cardW - 100, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(100, 116, 139), NSTextAlignmentLeft);

    // Field Labels
    drawText(@"Karunya Mail Address:", NSMakeRect(cardX + 35, cardY + 74, cardW - 70, 18), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(51, 65, 85), NSTextAlignmentLeft);
    drawText(@"Account Password:", NSMakeRect(cardX + 35, cardY + 134, cardW - 70, 18), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(51, 65, 85), NSTextAlignmentLeft);

    // Status Pill: configured endpoint vs reachability (Phase 4 — never
    // equate configuration with a reachable server).
    NSRect statusRc = NSMakeRect(cardX + 35, cardY + 252, cardW - 70, 24);
    NSString *stateLabel = @"OFFLINE";
    NSColor *stateBg = NSColorFromRGB(241, 245, 249);
    NSColor *stateFg = NSColorFromRGB(100, 116, 139);
    switch (m_serverState) {
        case ServerConnectionState::Connecting:
            stateLabel = [NSString stringWithFormat:@"● CONNECTING (%@:%u)", (m_configuredHost.length > 0 ? m_configuredHost : @"unconfigured"), m_configuredPort];
            stateBg = NSColorFromRGB(254, 243, 199);
            stateFg = NSColorFromRGB(180, 83, 9);
            break;
        case ServerConnectionState::Online:
            stateLabel = m_requiresSetup
                ? [NSString stringWithFormat:@"● ONLINE — Central Server (%@:%u) | First-run setup required", m_configuredHost, m_configuredPort]
                : [NSString stringWithFormat:@"● ONLINE — Central Server (%@:%u)", m_configuredHost, m_configuredPort];
            stateBg = NSColorFromRGB(236, 253, 245);
            stateFg = NSColorFromRGB(5, 150, 105);
            break;
        case ServerConnectionState::Offline:
            stateLabel = (m_configuredHost.length == 0)
                ? @"● OFFLINE — Server Unconfigured"
                : [NSString stringWithFormat:@"● OFFLINE — Server Unreachable (%@:%u)", m_configuredHost, m_configuredPort];
            stateBg = NSColorFromRGB(241, 245, 249);
            stateFg = NSColorFromRGB(100, 116, 139);
            break;
        case ServerConnectionState::AuthError:
            stateLabel = [NSString stringWithFormat:@"● AUTHENTICATION ERROR (%@:%u)", m_configuredHost, m_configuredPort];
            stateBg = NSColorFromRGB(254, 226, 226);
            stateFg = NSColorFromRGB(185, 28, 28);
            break;
        case ServerConnectionState::ServerError:
            stateLabel = [NSString stringWithFormat:@"● SERVER ERROR (%@:%u)", m_configuredHost, m_configuredPort];
            stateBg = NSColorFromRGB(254, 226, 226);
            stateFg = NSColorFromRGB(185, 28, 28);
            break;
    }
    drawPill(statusRc, stateLabel, stateBg, stateFg, [NSFont systemFontOfSize:12 weight:NSFontWeightMedium]);

    // Error Message Card
    if (!m_loginErrorMessage.empty()) {
        NSRect errRc = NSMakeRect(cardX + 35, cardY + 322, cardW - 70, 68);
        drawRoundedCard(errRc, 8, NSColorFromRGB(254, 242, 242), NSColorFromRGB(254, 202, 202), 1.0);
        NSString *errStr = [NSString stringWithUTF8String:m_loginErrorMessage.c_str()];
        drawText(errStr, NSMakeRect(cardX + 45, cardY + 326, cardW - 90, 60), [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold], NSColorFromRGB(220, 38, 38), NSTextAlignmentCenter);
    }

    // Guidance Bar
    NSRect hintRc = NSMakeRect(20, height - 32, width - 40, 20);
    drawText(@"Default Accounts: Admin (admin@karunya.edu)  •  Faculty (faculty@karunya.edu)  •  Student (student@karunya.edu)", hintRc, [NSFont systemFontOfSize:12], NSColorFromRGB(148, 163, 184), NSTextAlignmentCenter);
}

// -------------------------------------------------------------------------------------------------
// Top Nav Bar
// -------------------------------------------------------------------------------------------------
- (void)renderTopNav:(CGFloat)width {
    NSRect topRc = NSMakeRect(0, 0, width, 54);
    drawRoundedCard(topRc, 0, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    // Logo Icon
    NSRect logoRc = NSMakeRect(20, 9, 36, 36);
    if (m_logoImage) {
        [m_logoImage drawInRect:logoRc fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:YES hints:nil];
    } else {
        drawRoundedCard(logoRc, 8, NSColorFromRGB(37, 99, 235), nil, 0);
        drawText(@"KMS", logoRc, [NSFont boldSystemFontOfSize:13], [NSColor whiteColor], NSTextAlignmentCenter);
    }

    // Brand Name
    drawText(@"Karunya Monitoring System", NSMakeRect(66, 17, 220, 22), [NSFont boldSystemFontOfSize:15], NSColorFromRGB(15, 23, 42), NSTextAlignmentLeft);

    // Role Badge
    NSRect roleRc = NSMakeRect(295, 13, 160, 28);
    if (m_userRole == kms::core::UserRole::Admin) {
        drawPill(roleRc, @"● ADMIN CONSOLE", NSColorFromRGB(254, 243, 199), NSColorFromRGB(146, 64, 14), [NSFont boldSystemFontOfSize:12]);
    } else if (m_userRole == kms::core::UserRole::Faculty) {
        drawPill(roleRc, @"● FACULTY PORTAL", NSColorFromRGB(238, 242, 255), NSColorFromRGB(55, 48, 163), [NSFont boldSystemFontOfSize:12]);
    } else if (m_userRole == kms::core::UserRole::Student) {
        drawPill(roleRc, @"● STUDENT WORKSPACE", NSColorFromRGB(236, 253, 245), NSColorFromRGB(6, 95, 70), [NSFont boldSystemFontOfSize:12]);
    }

    // User Profile
    NSString *userStr = [NSString stringWithFormat:@"👤 %@ (%@)", [NSString stringWithUTF8String:m_authFullName.c_str()], [NSString stringWithUTF8String:m_authEmail.c_str()]];
    drawText(userStr, NSMakeRect(470, 18, width - 600, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(51, 65, 85), NSTextAlignmentLeft);

    // Sign Out Button
    NSRect btnLogoutRc = NSMakeRect(width - 120, 10, 100, 34);
    drawButton(btnLogoutRc, @"Sign Out ↪", NSColorFromRGB(239, 68, 68), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 6);
}

// -------------------------------------------------------------------------------------------------
// Sub Navigation (Tabs)
// -------------------------------------------------------------------------------------------------
- (void)renderSubNav:(CGFloat)width {
    NSRect tabNavRc = NSMakeRect(0, 54, width, 48);
    drawRoundedCard(tabNavRc, 0, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    std::vector<NSString*> tabs;
    int currentTabIdx = 0;

    if (m_userRole == kms::core::UserRole::Admin) {
        tabs = {@"👥 Faculty Directory", @"🎓 Student Roster", @"🏫 Classes & Labs", @"💻 Lab Workstations", @"🛡️ Audit Logs", @"👤 Admin Profile"};
        currentTabIdx = static_cast<int>(m_activeAdminTab);
    } else if (m_userRole == kms::core::UserRole::Faculty) {
        tabs = {@"🖥️ Live Workstations", @"⏱️ Section & Timing", @"👥 Students", @"🎮 Remote Controls", @"✋ Hand-Raises", @"👤 Faculty Profile"};
        currentTabIdx = static_cast<int>(m_activeFacultyTab);
    } else if (m_userRole == kms::core::UserRole::Student) {
        tabs = {@"📚 Active Lab Session", @"⚡ Security Policies", @"💻 Workstation Telemetry", @"👤 Student Profile"};
        currentTabIdx = static_cast<int>(m_activeStudentTab);
    }

    CGFloat tabW = (m_userRole == kms::core::UserRole::Student) ? 195 : 175;
    for (size_t i = 0; i < tabs.size(); ++i) {
        NSRect tabRc = NSMakeRect(20 + i * tabW, 60, tabW - 10, 36);
        if (static_cast<int>(i) == currentTabIdx) {
            drawButton(tabRc, tabs[i], NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:13], 8, NSColorFromRGB(199, 210, 254));
            // Bottom accent underline
            NSRect actLine = NSMakeRect(tabRc.origin.x + 14, 100, tabRc.size.width - 28, 2);
            [NSColorFromRGB(37, 99, 235) setFill];
            NSRectFill(actLine);
        } else {
            drawButton(tabRc, tabs[i], [NSColor whiteColor], NSColorFromRGB(100, 116, 139), [NSFont systemFontOfSize:13], 8);
        }
    }
}

// -------------------------------------------------------------------------------------------------
// Status Bar
// -------------------------------------------------------------------------------------------------
- (void)renderStatusBar:(CGFloat)width height:(CGFloat)height {
    NSRect statusRc = NSMakeRect(0, height - 32, width, 32);
    drawRoundedCard(statusRc, 0, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    // Phase 4: distinct connection states — configured endpoint, reachability,
    // authentication/session — never equating configuration with reachability.
    BOOL reachable = (m_serverState == ServerConnectionState::Online);
    drawDot(NSMakePoint(24, height - 16), 4, reachable ? NSColorFromRGB(16, 185, 129) : NSColorFromRGB(239, 68, 68));

    NSString *ep = [NSString stringWithFormat:@"%@:%u", m_configuredHost ? m_configuredHost : @"?", m_configuredPort];
    NSString *auth = m_isAuthenticated
        ? [NSString stringWithFormat:@"Auth:%s/%s", m_authRoleString.c_str(), m_authEmail.c_str()]
        : @"Auth:signed-out";
    NSString *sess = m_isAuthenticated ? @"Session:active" : @"Session:none";
    NSString *statusText = [NSString stringWithFormat:@"Cfg:%@ | %@ | %@ | %@ | Stations:%zu",
                            ep, reachable ? @"Reachable" : @"Unreachable", auth, sess, m_stations.size()];
    drawText(statusText, NSMakeRect(36, height - 24, width - 60, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(71, 85, 105), NSTextAlignmentLeft);
}

// -------------------------------------------------------------------------------------------------
// Admin Dashboard
// -------------------------------------------------------------------------------------------------
- (void)renderAdminDashboard:(CGFloat)width height:(CGFloat)height {
    (void)height;
    switch (m_activeAdminTab) {
    case AdminTab::FacultyData: [self renderAdminFacultyTab:width]; break;
    case AdminTab::StudentData: [self renderAdminStudentTab:width]; break;
    case AdminTab::Classes: [self renderAdminClassesTab:width]; break;
    case AdminTab::DeviceRegistry: [self renderAdminDevicesTab:width]; break;
    case AdminTab::AuditLogs: [self renderAdminAuditTab:width]; break;
    case AdminTab::Profile: [self renderAdminProfileTab:width]; break;
    }
}

- (void)renderAdminFacultyTab:(CGFloat)width {
    drawButton(NSMakeRect(20, 115, 160, 36), @"+ Add Faculty", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(190, 115, 210, 36), @"📁 Bulk Import Faculty (CSV)", NSColorFromRGB(5, 150, 105), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);

    std::vector<UiUserRecord> faculties;
    for (const auto& u : m_adminUsers) {
        if (u.role == "Faculty") faculties.push_back(u);
    }

    NSString *statStr = [NSString stringWithFormat:@"Registered: %zu Faculty", faculties.size()];
    drawPill(NSMakeRect(width - 200, 118, 180, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 165;
    CGFloat tableH = 40 + (faculties.empty() ? 1 : faculties.size()) * 36;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    // Table Header
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"KARUNYA MAIL", NSMakeRect(35, tableY + 10, 210, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"COURSE COORDINATOR / NAME", NSMakeRect(250, tableY + 10, 230, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"DEPARTMENT", NSMakeRect(490, tableY + 10, 200, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ASSIGNED CLASS / SECTION", NSMakeRect(700, tableY + 10, 220, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(width - 300, tableY + 10, 100, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTIONS", NSMakeRect(width - 180, tableY + 10, 160, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (faculties.empty()) {
        drawText(@"No faculty records registered yet. Click '+ Add Faculty' or '📁 Bulk Import Faculty (CSV)' to enroll faculty.",
                 NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184), NSTextAlignmentCenter);
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < faculties.size(); ++i) {
        const auto& f = faculties[i];
        if (i % 2 == 1) {
            [NSColorFromRGB(248, 250, 252) setFill];
            NSRectFill(NSMakeRect(20, rowY, width - 40, 36));
        }

        drawText([NSString stringWithUTF8String:f.email.c_str()], NSMakeRect(35, rowY + 8, 210, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:f.fullName.c_str()], NSMakeRect(250, rowY + 8, 230, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        std::string deptStr = f.department.empty() ? "Computer Science & Engineering" : f.department;
        drawText([NSString stringWithUTF8String:deptStr.c_str()], NSMakeRect(490, rowY + 8, 200, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSString *assignedCls = f.assignedClassName.empty() ? @"Unassigned" : [NSString stringWithUTF8String:f.assignedClassName.c_str()];
        drawText(assignedCls, NSMakeRect(700, rowY + 8, 220, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));

        drawPill(NSMakeRect(width - 310, rowY + 6, 95, 22), @"● Active", NSColorFromRGB(236, 253, 245), NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:11]);

        drawButton(NSMakeRect(width - 200, rowY + 5, 85, 26), @"✏️ Edit", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:11], 6);
        drawButton(NSMakeRect(width - 105, rowY + 5, 80, 26), @"🗑️ Delete", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11], 6);

        rowY += 36;
    }
}

- (void)renderAdminStudentTab:(CGFloat)width {
    drawButton(NSMakeRect(20, 115, 160, 36), @"+ Add Student", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(190, 115, 210, 36), @"📁 Bulk Import Students (CSV)", NSColorFromRGB(5, 150, 105), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);

    std::vector<UiUserRecord> students;
    for (const auto& u : m_adminUsers) {
        if (u.role == "Student") students.push_back(u);
    }

    NSString *statStr = [NSString stringWithFormat:@"Enrolled: %zu Students", students.size()];
    drawPill(NSMakeRect(width - 200, 118, 180, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 165;
    CGFloat tableH = 40 + (students.empty() ? 1 : students.size()) * 36;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"KARUNYA MAIL", NSMakeRect(35, tableY + 10, 190, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"REGISTER NO", NSMakeRect(230, tableY + 10, 140, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ASSIGNED CLASS / SECTION", NSMakeRect(380, tableY + 10, 190, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"MAC ADDRESS", NSMakeRect(580, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"IP / HOSTNAME", NSMakeRect(770, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(width - 300, tableY + 10, 100, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTIONS", NSMakeRect(width - 180, tableY + 10, 160, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (students.empty()) {
        drawText(@"No student records enrolled yet. Click '+ Add Student' or '📁 Bulk Import Students (CSV)' to enroll students.",
                 NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184), NSTextAlignmentCenter);
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < students.size(); ++i) {
        const auto& s = students[i];
        if (i % 2 == 1) {
            [NSColorFromRGB(248, 250, 252) setFill];
            NSRectFill(NSMakeRect(20, rowY, width - 40, 36));
        }

        drawText([NSString stringWithUTF8String:s.email.c_str()], NSMakeRect(35, rowY + 8, 190, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSString *reg = s.registrationNumber.empty() ? @"-" : [NSString stringWithUTF8String:s.registrationNumber.c_str()];
        drawText(reg, NSMakeRect(230, rowY + 8, 140, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSString *cls = s.assignedClassName.empty() ? @"Unassigned" : [NSString stringWithUTF8String:s.assignedClassName.c_str()];
        drawText(cls, NSMakeRect(380, rowY + 8, 190, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));

        NSString *mac = s.macAddress.empty() ? @"-" : [NSString stringWithUTF8String:s.macAddress.c_str()];
        NSString *ip = s.ipOrHostname.empty() ? @"-" : [NSString stringWithUTF8String:s.ipOrHostname.c_str()];
        NSFont *codeFont = [NSFont fontWithName:@"Menlo" size:12];
        if (!codeFont) codeFont = [NSFont systemFontOfSize:12];
        drawText(mac, NSMakeRect(580, rowY + 8, 180, 20), codeFont, NSColorFromRGB(71, 85, 105));
        drawText(ip, NSMakeRect(770, rowY + 8, 180, 20), codeFont, NSColorFromRGB(71, 85, 105));

        drawPill(NSMakeRect(width - 310, rowY + 6, 95, 22), @"● Enrolled", NSColorFromRGB(239, 246, 255), NSColorFromRGB(29, 78, 216), [NSFont boldSystemFontOfSize:11]);

        drawButton(NSMakeRect(width - 200, rowY + 5, 85, 26), @"✏️ Edit", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:11], 6);
        drawButton(NSMakeRect(width - 105, rowY + 5, 80, 26), @"🗑️ Delete", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11], 6);

        rowY += 36;
    }
}

- (void)renderFacultyStudentsTab:(CGFloat)width {
    // Faculty-scoped roster from per-class endpoints. (GET /users is
    // Admin-only and always comes back empty for faculty.)
    const auto &students = m_facultyRoster;

    NSString *statStr = [NSString stringWithFormat:@"Enrolled: %zu Students", students.size()];
    drawPill(NSMakeRect(width - 200, 118, 180, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 165;
    CGFloat tableH = 40 + (students.empty() ? 1 : students.size()) * 36;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"KARUNYA MAIL", NSMakeRect(35, tableY + 10, 190, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"REGISTER NO", NSMakeRect(230, tableY + 10, 140, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ASSIGNED CLASS / SECTION", NSMakeRect(380, tableY + 10, 190, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"MAC ADDRESS", NSMakeRect(580, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"IP / HOSTNAME", NSMakeRect(770, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(width - 300, tableY + 10, 100, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (students.empty()) {
        drawText(@"No students enrolled in your classes yet. Students appear here once the Administrator assigns them to your class.",
                 NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184), NSTextAlignmentCenter);
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < students.size(); ++i) {
        const auto& s = students[i];
        if (i % 2 == 1) {
            [NSColorFromRGB(248, 250, 252) setFill];
            NSRectFill(NSMakeRect(20, rowY, width - 40, 36));
        }

        drawText([NSString stringWithUTF8String:s.email.c_str()], NSMakeRect(35, rowY + 8, 190, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSString *reg = s.registrationNumber.empty() ? @"-" : [NSString stringWithUTF8String:s.registrationNumber.c_str()];
        drawText(reg, NSMakeRect(230, rowY + 8, 140, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSString *cls = s.assignedClassName.empty() ? @"-" : [NSString stringWithUTF8String:s.assignedClassName.c_str()];
        drawText(cls, NSMakeRect(380, rowY + 8, 190, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));

        NSString *mac = s.macAddress.empty() ? @"-" : [NSString stringWithUTF8String:s.macAddress.c_str()];
        NSString *ip = s.ipOrHostname.empty() ? @"-" : [NSString stringWithUTF8String:s.ipOrHostname.c_str()];
        NSFont *codeFont = [NSFont fontWithName:@"Menlo" size:12];
        if (!codeFont) codeFont = [NSFont systemFontOfSize:12];
        drawText(mac, NSMakeRect(580, rowY + 8, 180, 20), codeFont, NSColorFromRGB(71, 85, 105));
        drawText(ip, NSMakeRect(770, rowY + 8, 180, 20), codeFont, NSColorFromRGB(71, 85, 105));

        if (s.isActive) {
            drawPill(NSMakeRect(width - 310, rowY + 6, 95, 22), @"● Active", NSColorFromRGB(236, 253, 245), NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:11]);
        } else {
            drawPill(NSMakeRect(width - 310, rowY + 6, 95, 22), @"● Disabled", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11]);
        }

        rowY += 36;
    }
}

- (void)renderAdminClassesTab:(CGFloat)width {
    drawButton(NSMakeRect(20, 115, 150, 36), @"+ Create Class", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(180, 115, 160, 36), @"🔗 Assign Faculty", NSColorFromRGB(124, 58, 237), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(350, 115, 170, 36), @"👥 Assign Students", NSColorFromRGB(217, 119, 6), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);

    NSString *statStr = [NSString stringWithFormat:@"Active Classes: %zu", m_adminClasses.size()];
    drawPill(NSMakeRect(width - 200, 118, 180, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 165;
    CGFloat tableH = 40 + (m_adminClasses.empty() ? 1 : m_adminClasses.size()) * 40;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"COURSE CODE", NSMakeRect(35, tableY + 10, 110, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"COURSE NAME", NSMakeRect(150, tableY + 10, 250, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"SECTION", NSMakeRect(410, tableY + 10, 100, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ASSIGNED FACULTY", NSMakeRect(520, tableY + 10, 190, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"LAB ROOM & SCHEDULE", NSMakeRect(720, tableY + 10, 240, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ENROLLED", NSMakeRect(width - 300, tableY + 10, 100, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTIONS", NSMakeRect(width - 180, tableY + 10, 160, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (m_adminClasses.empty()) {
        drawText(@"No academic lab classes created yet. Click '+ Create Class' to schedule laboratory modules.",
                 NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184), NSTextAlignmentCenter);
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < m_adminClasses.size(); ++i) {
        const auto& c = m_adminClasses[i];
        if (i % 2 == 1) {
            [NSColorFromRGB(248, 250, 252) setFill];
            NSRectFill(NSMakeRect(20, rowY, width - 40, 40));
        }

        drawText([NSString stringWithUTF8String:c.courseCode.c_str()], NSMakeRect(35, rowY + 10, 110, 20), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:c.courseName.c_str()], NSMakeRect(150, rowY + 10, 250, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:c.section.c_str()], NSMakeRect(410, rowY + 10, 100, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSString *fac = c.assignedFacultyEmail.empty() ? @"Unassigned" : [NSString stringWithUTF8String:c.assignedFacultyEmail.c_str()];
        drawText(fac, NSMakeRect(520, rowY + 10, 190, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(100, 116, 139));
        NSString *sched = [NSString stringWithFormat:@"%s (%s)", c.labRoom.c_str(), c.scheduleTiming.c_str()];
        drawText(sched, NSMakeRect(720, rowY + 10, 240, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(51, 65, 85));

        NSString *enrolledStr = [NSString stringWithFormat:@"%d Students", c.studentCount];
        drawPill(NSMakeRect(width - 310, rowY + 8, 95, 24), enrolledStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:11]);

        drawButton(NSMakeRect(width - 200, rowY + 7, 85, 26), @"✏️ Edit", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:11], 6);
        drawButton(NSMakeRect(width - 105, rowY + 7, 80, 26), @"🗑️ Delete", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11], 6);

        rowY += 40;
    }
}

- (void)renderAdminDevicesTab:(CGFloat)width {
    drawPill(NSMakeRect(20, 115, 180, 30), [NSString stringWithFormat:@"Total Stations: %zu", m_stations.size()],
             NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 158;
    CGFloat tableH = 40 + (m_stations.empty() ? 1 : m_stations.size()) * 36;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"WORKSTATION HOSTNAME", NSMakeRect(35, tableY + 10, 190, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"IP ADDRESS", NSMakeRect(230, tableY + 10, 150, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"MAC ADDRESS", NSMakeRect(390, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ASSIGNED STUDENT / SEAT", NSMakeRect(580, tableY + 10, 190, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"OPERATING SYSTEM", NSMakeRect(780, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(width - 300, tableY + 10, 100, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTIONS", NSMakeRect(width - 180, tableY + 10, 160, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (m_stations.empty()) {
        drawText(@"No lab workstations registered yet. Workstations appear when students are imported with IP/MAC or native agents connect.",
                 NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184), NSTextAlignmentCenter);
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < m_stations.size(); ++i) {
        const auto& st = m_stations[i];
        if (i % 2 == 1) {
            [NSColorFromRGB(248, 250, 252) setFill];
            NSRectFill(NSMakeRect(20, rowY, width - 40, 36));
        }

        drawText([NSString stringWithUTF8String:st.hostname.c_str()], NSMakeRect(35, rowY + 8, 190, 20), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSFont *cFont = [NSFont fontWithName:@"Menlo" size:12];
        if (!cFont) cFont = [NSFont systemFontOfSize:12];
        drawText([NSString stringWithUTF8String:st.ipAddress.c_str()], NSMakeRect(230, rowY + 8, 150, 20), cFont, NSColorFromRGB(71, 85, 105));
        drawText([NSString stringWithUTF8String:st.macAddress.c_str()], NSMakeRect(390, rowY + 8, 180, 20), cFont, NSColorFromRGB(71, 85, 105));
        NSString *stud = st.studentReg.empty() ? @"-" : [NSString stringWithUTF8String:st.studentReg.c_str()];
        drawText(stud, NSMakeRect(580, rowY + 8, 190, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSString *os = st.osInfo.empty() ? @"macOS" : [NSString stringWithUTF8String:st.osInfo.c_str()];
        drawText(os, NSMakeRect(780, rowY + 8, 180, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));

        if (st.isOnline) {
            drawPill(NSMakeRect(width - 310, rowY + 6, 95, 22), @"● Online", NSColorFromRGB(236, 253, 245), NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:11]);
        } else {
            drawPill(NSMakeRect(width - 310, rowY + 6, 95, 22), @"● Offline", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11]);
        }

        drawButton(NSMakeRect(width - 200, rowY + 5, 85, 26), @"✏️ Edit", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:11], 6);
        drawButton(NSMakeRect(width - 105, rowY + 5, 80, 26), @"🗑️ Delete", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11], 6);

        rowY += 36;
    }
}

- (void)renderAdminAuditTab:(CGFloat)width {
    NSString *statStr = [NSString stringWithFormat:@"Recent Audit Events: %zu", m_auditEvents.size()];
    drawPill(NSMakeRect(width - 240, 118, 220, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 160;
    CGFloat tableH = 40 + (m_auditEvents.empty() ? 1 : m_auditEvents.size()) * 36;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"TIMESTAMP", NSMakeRect(35, tableY + 10, 160, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"PRINCIPAL", NSMakeRect(205, tableY + 10, 220, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTION", NSMakeRect(435, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(625, tableY + 10, 100, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"DETAILS", NSMakeRect(735, tableY + 10, width - 880, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"CLIENT IP", NSMakeRect(width - 130, tableY + 10, 110, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (m_auditEvents.empty()) {
        drawText(@"No audit events recorded in database yet.", NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184));
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < m_auditEvents.size(); ++i) {
        const auto& ev = m_auditEvents[i];
        std::string timeStr = ev.timestamp;
        if (timeStr.length() > 19) timeStr = timeStr.substr(0, 19);

        drawText([NSString stringWithUTF8String:timeStr.c_str()], NSMakeRect(35, rowY + 8, 160, 20), [NSFont systemFontOfSize:12], NSColorFromRGB(100, 116, 139));
        drawText([NSString stringWithUTF8String:ev.actorId.c_str()], NSMakeRect(205, rowY + 8, 220, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:ev.action.c_str()], NSMakeRect(435, rowY + 8, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(37, 99, 235));

        if (ev.outcome == "SUCCESS") {
            drawPill(NSMakeRect(625, rowY + 6, 75, 22), @"SUCCESS", NSColorFromRGB(236, 253, 245), NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:10]);
        } else {
            drawPill(NSMakeRect(625, rowY + 6, 75, 22), @"FAILED", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:10]);
        }

        drawText([NSString stringWithUTF8String:ev.detailsJson.c_str()], NSMakeRect(735, rowY + 8, width - 880, 20), [NSFont systemFontOfSize:12], NSColorFromRGB(51, 65, 85));
        drawText([NSString stringWithUTF8String:ev.ipAddress.c_str()], NSMakeRect(width - 130, rowY + 8, 110, 20), [NSFont systemFontOfSize:12], NSColorFromRGB(100, 116, 139));

        rowY += 36;
    }
}

- (void)renderAdminProfileTab:(CGFloat)width {
    CGFloat cardW = 680;
    CGFloat cardH = 410;
    CGFloat cardX = (width - cardW) / 2.0;
    CGFloat cardY = 125;

    NSRect cardRc = NSMakeRect(cardX, cardY, cardW, cardH);
    drawRoundedCard(cardRc, 16, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawPill(NSMakeRect(cardX + 24, cardY + 20, 40, 40), @"🛡️", NSColorFromRGB(254, 243, 199), NSColorFromRGB(146, 64, 14), [NSFont systemFontOfSize:18]);
    drawText(@"Administrator Identity Profile", NSMakeRect(cardX + 76, cardY + 18, cardW - 100, 22), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));
    drawText(@"Karunya Monitoring System Enterprise Security Authority", NSMakeRect(cardX + 76, cardY + 42, cardW - 100, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(100, 116, 139));

    // Profile Details
    CGFloat fieldY = cardY + 85;
    drawText(@"ACCOUNT IDENTIFIER (MAIL):", NSMakeRect(cardX + 24, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_authEmail.c_str()], NSMakeRect(cardX + 24, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:15], NSColorFromRGB(15, 23, 42));

    drawText(@"DESIGNATION / FULL NAME:", NSMakeRect(cardX + 340, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_authFullName.c_str()], NSMakeRect(cardX + 340, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:15], NSColorFromRGB(15, 23, 42));

    fieldY += 65;
    drawText(@"SECURITY PRIVILEGE LEVEL:", NSMakeRect(cardX + 24, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    drawPill(NSMakeRect(cardX + 24, fieldY + 20, 170, 26), @"● Super Administrator", NSColorFromRGB(254, 243, 199), NSColorFromRGB(146, 64, 14), [NSFont boldSystemFontOfSize:12]);

    drawText(@"TARGET KMS SERVER:", NSMakeRect(cardX + 340, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    NSString *portStr = [NSString stringWithFormat:@"%@:%u (REST API)", m_configuredHost, m_configuredPort];
    drawText(portStr, NSMakeRect(cardX + 340, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    fieldY += 75;
    drawRoundedCard(NSMakeRect(cardX + 24, fieldY, cardW - 48, 60), 10, NSColorFromRGB(248, 250, 252), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"🔐 Enterprise Identity Protected with Argon2id Password Cryptography & Audit Logging.",
             NSMakeRect(cardX + 36, fieldY + 20, cardW - 72, 24), [NSFont systemFontOfSize:12 weight:NSFontWeightMedium], NSColorFromRGB(51, 65, 85));

    // Change Password Button
    NSRect btnPassRc = NSMakeRect(cardX + 24, cardY + cardH - 58, 200, 38);
    drawButton(btnPassRc, @"Change Password", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
}

// -------------------------------------------------------------------------------------------------
// Faculty Dashboard
// -------------------------------------------------------------------------------------------------
- (void)renderFacultyDashboard:(CGFloat)width height:(CGFloat)height {
    switch (m_activeFacultyTab) {
    case FacultyTab::LiveGrid: [self renderFacultyGridTab:width height:height]; break;
    case FacultyTab::ClassSectionTiming: [self renderFacultySectionTimingTab:width]; break;
    case FacultyTab::StudentManagement: [self renderFacultyStudentsTab:width]; break;
    case FacultyTab::RemoteControls: [self renderFacultyControlsTab:width]; break;
    case FacultyTab::HandRaises: [self renderFacultyHandRaisesTab:width]; break;
    case FacultyTab::Profile: [self renderFacultyProfileTab:width]; break;
    }
}

- (void)renderFacultyGridTab:(CGFloat)width height:(CGFloat)height {
    // Quick Action Toolbar
    drawButton(NSMakeRect(20, 112, 130, 34), @"🔒 Lock All", NSColorFromRGB(239, 68, 68), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(160, 112, 130, 34), @"🔓 Unlock All", NSColorFromRGB(16, 185, 129), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(300, 112, 130, 34), @"📢 Broadcast", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(440, 112, 140, 34), @"⚡ Enforce Rules", NSColorFromRGB(124, 58, 237), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(590, 112, 140, 34), @"💬 Announcement", NSColorFromRGB(13, 148, 136), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(740, 112, 130, 34), @"🌐 Remote URL", NSColorFromRGB(79, 70, 229), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(880, 112, 130, 34), @"⚡ Reboot Lab", NSColorFromRGB(217, 119, 6), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);

    if (m_stations.empty()) {
        NSRect emptyRc = NSMakeRect(20, 165, width - 40, 200);
        drawRoundedCard(emptyRc, 12, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);
        drawText(@"No registered workstations.",
                 emptyRc, [NSFont systemFontOfSize:14], NSColorFromRGB(100, 116, 139), NSTextAlignmentCenter);
        return;
    }

    CGFloat startY = 158;
    int cols = 4;
    if (width > 1200) cols = 6;
    if (width > 1500) cols = 8;

    CGFloat tileW = (width - 40 - (cols - 1) * 12) / cols;
    CGFloat tileH = 140;
    CGFloat thumbH = 88;

    for (size_t i = 0; i < m_stations.size(); ++i) {
        int r = static_cast<int>(i / cols);
        int c = static_cast<int>(i % cols);
        CGFloat x = 20 + c * (tileW + 12);
        CGFloat y = startY + r * (tileH + 12);

        if (y + tileH > height - 38) break;

        auto& st = m_stations[i];
        st.cardRect = NSMakeRect(x, y, tileW, tileH);

        NSColor *cardBorder = st.isLocked ? NSColorFromRGB(239, 68, 68) : (st.handRaised ? NSColorFromRGB(245, 158, 11) : NSColorFromRGB(226, 232, 240));
        drawRoundedCard(st.cardRect, 10, [NSColor whiteColor], cardBorder, st.isLocked || st.handRaised ? 2.0 : 1.0);

        // Screen Mirror / Standby Container
        NSRect thumbRc = NSMakeRect(x + 4, y + 4, tileW - 8, thumbH);
        drawRoundedCard(thumbRc, 6, NSColorFromRGB(241, 245, 249), nil, 0);

        if (st.isLocked) {
            drawRoundedCard(thumbRc, 6, NSColorFromRGB(254, 242, 242), nil, 0);
            drawText(@"🔒 WORKSTATION LOCKED", thumbRc, [NSFont boldSystemFontOfSize:12], NSColorFromRGB(220, 38, 38), NSTextAlignmentCenter);
        } else if (st.isOnline) {
            bool rendered = false;
            KmsApiClient::ScreenFrameResult frameBuf;
            std::string fetchKey = st.deviceId;
            auto cachedOpt = kms::console::api::FrameRefreshManager::instance().getCachedFrame(fetchKey);
            if (cachedOpt && !cachedOpt->data.empty()) {
                frameBuf.data = cachedOpt->data;
                frameBuf.width = cachedOpt->width > 0 ? cachedOpt->width : 320;
                frameBuf.height = cachedOpt->height > 0 ? cachedOpt->height : 180;
            }
            if (!frameBuf.data.empty()) {
                const uint8_t* p = frameBuf.data.data();
                size_t len = frameBuf.data.size();
                if (len >= 54 && p[0] == 'B' && p[1] == 'M') {
                    NSData* bmpData = [NSData dataWithBytes:p length:len];
                    NSImage* img = [[NSImage alloc] initWithData:bmpData];
                    if (img) {
                        [img drawInRect:thumbRc fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
                        rendered = true;
                    }
                } else if (len >= static_cast<size_t>(frameBuf.width * frameBuf.height * 4)) {
                    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
                    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, p, frameBuf.width * frameBuf.height * 4, NULL);
                    CGImageRef cgImg = CGImageCreate(
                        frameBuf.width, frameBuf.height, 8, 32, frameBuf.width * 4,
                        colorSpace, static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little) | static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst),
                        provider, NULL, false, kCGRenderingIntentDefault
                    );
                    if (cgImg) {
                        NSGraphicsContext* gc = [NSGraphicsContext currentContext];
                        CGContextRef ctx = [gc CGContext];
                        CGContextSaveGState(ctx);
                        NSRectClip(thumbRc);
                        CGContextDrawImage(ctx, thumbRc, cgImg);
                        CGContextRestoreGState(ctx);
                        CGImageRelease(cgImg);
                        rendered = true;
                    }
                    CGDataProviderRelease(provider);
                    CGColorSpaceRelease(colorSpace);
                }
            }
            if (!rendered) {
                // Phase 6: honest state from the frame engine — the previous
                // "Live Feed Active" placeholder is never shown as a live view.
                NSString* stateText = @"Awaiting frame";
                if (!fetchKey.empty()) {
                    auto fs = kms::console::api::FrameRefreshManager::instance().frameStatus(fetchKey);
                    if (fs.statusText.find("FORBIDDEN") != std::string::npos ||
                        fs.statusText.find("UNAUTHORIZED") != std::string::npos) {
                        stateText = @"Denied";
                    } else if (fs.known && fs.state == kms::console::api::FrameState::Error) {
                        stateText = @"Capture failed";
                    } else if (fs.inFlight) {
                        stateText = @"Syncing…";
                    } else if (fs.hasData) {
                        stateText = @"Stale frame";
                    }
                }
                drawText(stateText, thumbRc, [NSFont boldSystemFontOfSize:11], NSColorFromRGB(100, 116, 139), NSTextAlignmentCenter);
            }
        } else {
            drawText(@"○ Standby / Offline", thumbRc, [NSFont systemFontOfSize:11], NSColorFromRGB(148, 163, 184), NSTextAlignmentCenter);
        }

        // Hostname & Seat
        NSString *wHost = [NSString stringWithUTF8String:st.hostname.c_str()];
        NSString *wReg = [NSString stringWithUTF8String:st.studentReg.c_str()];
        drawText(wHost, NSMakeRect(x + 8, y + thumbH + 8, tileW - 70, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(15, 23, 42));
        drawText(wReg, NSMakeRect(x + 8, y + thumbH + 24, tileW - 70, 16), [NSFont systemFontOfSize:11], NSColorFromRGB(100, 116, 139));

        if (st.handRaised) {
            drawPill(NSMakeRect(x + tileW - 60, y + thumbH + 10, 52, 22), @"✋ Help", NSColorFromRGB(254, 243, 199), NSColorFromRGB(180, 83, 9), [NSFont boldSystemFontOfSize:10]);
        } else if (st.isOnline) {
            drawDot(NSMakePoint(x + tileW - 16, y + thumbH + 20), 4, NSColorFromRGB(16, 185, 129));
        }
    }
}

- (void)renderFacultySectionTimingTab:(CGFloat)width {
    if (m_activeCourseCode.empty() || m_activeCourseCode == "No active laboratory session.") {
        NSRect emptyRc = NSMakeRect(20, 120, width - 40, 180);
        drawRoundedCard(emptyRc, 12, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);
        drawText(@"No active laboratory session.", emptyRc, [NSFont boldSystemFontOfSize:16], NSColorFromRGB(100, 116, 139), NSTextAlignmentCenter);
        return;
    }

    drawMetricStatCard(NSMakeRect(20, 115, 240, 80), @"ACTIVE SECTION", [NSString stringWithUTF8String:m_activeSection.c_str()], @"Current Assigned Cohort", NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(275, 115, 240, 80), @"SCHEDULED TIMING", [NSString stringWithUTF8String:m_activeTiming.c_str()], @"Live Laboratory Window", NSColorFromRGB(16, 185, 129), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(530, 115, 240, 80), @"ASSIGNED ROOM", [NSString stringWithUTF8String:m_activeRoom.c_str()], @"Department Facility", NSColorFromRGB(124, 58, 237), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(785, 115, 240, 80), @"TOTAL STUDENTS", [NSString stringWithFormat:@"%zu Registered", m_stations.size()], @"Assigned to Section", NSColorFromRGB(217, 119, 6), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);

    CGFloat cardW = width - 40;
    CGFloat cardH = 320;
    CGFloat cardX = 20;
    CGFloat cardY = 215;

    NSRect cardRc = NSMakeRect(cardX, cardY, cardW, cardH);
    drawRoundedCard(cardRc, 16, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawText(@"Active Course & Laboratory Session Configuration", NSMakeRect(cardX + 24, cardY + 20, cardW - 48, 24), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));

    drawText(@"COURSE CODE & TITLE:", NSMakeRect(cardX + 24, cardY + 65, 300, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    NSString *courseFull = [NSString stringWithFormat:@"%s — %s", m_activeCourseCode.c_str(), m_activeCourseName.c_str()];
    drawText(courseFull, NSMakeRect(cardX + 24, cardY + 85, cardW - 48, 22), [NSFont boldSystemFontOfSize:15], NSColorFromRGB(15, 23, 42));

    drawText(@"ASSIGNED FACULTY INSTRUCTOR:", NSMakeRect(cardX + 24, cardY + 125, 300, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    NSString *facFull = [NSString stringWithFormat:@"%s (%s)", m_activeFacultyName.c_str(), m_activeFacultyEmail.c_str()];
    drawText(facFull, NSMakeRect(cardX + 24, cardY + 145, cardW - 48, 22), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(51, 65, 85));

    // Action Buttons
    NSRect btnCfgRc = NSMakeRect(cardX + 24, cardY + 200, 220, 38);
    drawButton(btnCfgRc, @"⚙️ Configure Lab Timing", NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:13], 8, NSColorFromRGB(203, 213, 225));

    NSRect btnLaunchRc = NSMakeRect(cardX + 260, cardY + 200, 240, 38);
    drawButton(btnLaunchRc, @"🚀 Launch Live Lab Session", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
}

- (void)renderFacultyControlsTab:(CGFloat)width {
    drawText(@"Centralized Laboratory Remote Management & Discipline Controls",
             NSMakeRect(20, 120, width - 40, 28), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));

    drawButton(NSMakeRect(20, 170, 180, 48), @"🔒 Lock All Stations", NSColorFromRGB(239, 68, 68), [NSColor whiteColor], [NSFont boldSystemFontOfSize:14], 8);
    drawButton(NSMakeRect(215, 170, 180, 48), @"🔓 Unlock All Stations", NSColorFromRGB(16, 185, 129), [NSColor whiteColor], [NSFont boldSystemFontOfSize:14], 8);
    drawButton(NSMakeRect(410, 170, 200, 48), @"⚡ Enforce Security Rules", NSColorFromRGB(124, 58, 237), [NSColor whiteColor], [NSFont boldSystemFontOfSize:14], 8);

    drawButton(NSMakeRect(20, 235, 180, 48), @"💬 Push Announcement", NSColorFromRGB(13, 148, 136), [NSColor whiteColor], [NSFont boldSystemFontOfSize:14], 8);
    drawButton(NSMakeRect(215, 235, 180, 48), @"🌐 Launch Remote URL", NSColorFromRGB(79, 70, 229), [NSColor whiteColor], [NSFont boldSystemFontOfSize:14], 8);
    drawButton(NSMakeRect(410, 235, 200, 48), @"⚡ Reboot Entire Lab", NSColorFromRGB(217, 119, 6), [NSColor whiteColor], [NSFont boldSystemFontOfSize:14], 8);
}

- (void)renderFacultyHandRaisesTab:(CGFloat)width {
    drawText(@"Live Student Hand-Raise Queue", NSMakeRect(20, 120, width - 40, 28), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));

    if (!m_studentHandRaised) {
        NSRect cardRc = NSMakeRect(20, 160, width - 40, 160);
        drawRoundedCard(cardRc, 12, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);
        drawText(@"✋ No pending student assistance requests at this time.", cardRc, [NSFont systemFontOfSize:14], NSColorFromRGB(100, 116, 139), NSTextAlignmentCenter);
        return;
    }

    NSRect itemRc = NSMakeRect(20, 160, width - 40, 72);
    drawRoundedCard(itemRc, 10, [NSColor whiteColor], NSColorFromRGB(245, 158, 11), 1.5);
    drawPill(NSMakeRect(36, 176, 40, 40), @"✋", NSColorFromRGB(254, 243, 199), NSColorFromRGB(180, 83, 9), [NSFont systemFontOfSize:18]);

    drawText(@"Student flagged instructor for doubt resolution / assistance.", NSMakeRect(90, 186, width - 300, 20), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    drawButton(NSMakeRect(width - 180, 178, 140, 36), @"✓ Resolve Hand", NSColorFromRGB(16, 185, 129), [NSColor whiteColor], [NSFont boldSystemFontOfSize:12], 8);
}

- (void)renderFacultyProfileTab:(CGFloat)width {
    CGFloat cardW = 680;
    CGFloat cardH = 380;
    CGFloat cardX = (width - cardW) / 2.0;
    CGFloat cardY = 125;

    NSRect cardRc = NSMakeRect(cardX, cardY, cardW, cardH);
    drawRoundedCard(cardRc, 16, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawPill(NSMakeRect(cardX + 24, cardY + 20, 40, 40), @"👤", NSColorFromRGB(238, 242, 255), NSColorFromRGB(55, 48, 163), [NSFont systemFontOfSize:18]);
    drawText(@"Faculty Instructor Profile", NSMakeRect(cardX + 76, cardY + 18, cardW - 100, 22), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));
    drawText(@"Karunya Institute of Technology & Sciences — Department Faculty", NSMakeRect(cardX + 76, cardY + 42, cardW - 100, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(100, 116, 139));

    CGFloat fieldY = cardY + 85;
    drawText(@"KARUNYA MAIL ADDRESS:", NSMakeRect(cardX + 24, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_authEmail.c_str()], NSMakeRect(cardX + 24, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:15], NSColorFromRGB(15, 23, 42));

    drawText(@"FACULTY INSTRUCTOR NAME:", NSMakeRect(cardX + 340, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_authFullName.c_str()], NSMakeRect(cardX + 340, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:15], NSColorFromRGB(15, 23, 42));

    fieldY += 65;
    drawText(@"ASSIGNED COURSE MODULE:", NSMakeRect(cardX + 24, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    NSString *cName = m_activeCourseName.empty() ? @"Unassigned" : [NSString stringWithUTF8String:m_activeCourseName.c_str()];
    drawText(cName, NSMakeRect(cardX + 24, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    drawText(@"ACTIVE LAB SECTION:", NSMakeRect(cardX + 340, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    NSString *sec = m_activeSection.empty() ? @"Unassigned" : [NSString stringWithUTF8String:m_activeSection.c_str()];
    drawText(sec, NSMakeRect(cardX + 340, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    NSRect btnPassRc = NSMakeRect(cardX + 24, cardY + cardH - 58, 200, 38);
    drawButton(btnPassRc, @"Change Password", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
}

// -------------------------------------------------------------------------------------------------
// Student Dashboard
// -------------------------------------------------------------------------------------------------
- (void)renderStudentDashboard:(CGFloat)width height:(CGFloat)height {
    (void)height;
    switch (m_activeStudentTab) {
    case StudentTab::ActiveSession: [self renderStudentSessionTab:width]; break;
    case StudentTab::EnforcedRules: [self renderStudentRulesTab:width]; break;
    case StudentTab::Telemetry: [self renderStudentTelemetryTab:width]; break;
    case StudentTab::Profile: [self renderFacultyProfileTab:width]; break;
    }
}

- (void)renderStudentSessionTab:(CGFloat)width {
    CGFloat cardW = width - 80;
    CGFloat cardH = 360;
    CGFloat cardX = 40;
    CGFloat cardY = 125;

    NSRect cardRc = NSMakeRect(cardX, cardY, cardW, cardH);
    drawRoundedCard(cardRc, 16, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawText(@"Enrolled Laboratory Session Details", NSMakeRect(cardX + 30, cardY + 24, 400, 24), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));

    if (!m_studentHasActiveSession) {
        drawPill(NSMakeRect(cardX + cardW - 220, cardY + 22, 190, 26), @"○ STANDBY (NO SESSION)", NSColorFromRGB(241, 245, 249), NSColorFromRGB(100, 116, 139), [NSFont boldSystemFontOfSize:11]);
        drawText(@"No active laboratory session.", NSMakeRect(cardX + 30, cardY + 120, cardW - 60, 30), [NSFont boldSystemFontOfSize:16], NSColorFromRGB(100, 116, 139), NSTextAlignmentCenter);
        return;
    }

    drawPill(NSMakeRect(cardX + cardW - 260, cardY + 22, 230, 26), @"● LIVE SESSION MONITORED", NSColorFromRGB(236, 253, 245), NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:11]);

    CGFloat midW = (cardW - 80) / 2.0;
    NSRect sub1 = NSMakeRect(cardX + 30, cardY + 65, midW, 175);
    drawRoundedCard(sub1, 10, NSColorFromRGB(248, 250, 252), NSColorFromRGB(241, 245, 249), 1.0);

    NSRect sub2 = NSMakeRect(cardX + 50 + midW, cardY + 65, midW, 175);
    drawRoundedCard(sub2, 10, NSColorFromRGB(248, 250, 252), NSColorFromRGB(241, 245, 249), 1.0);

    // Column 1
    drawText(@"COURSE & MODULE CODE", NSMakeRect(sub1.origin.x + 16, sub1.origin.y + 14, midW - 32, 16), [NSFont boldSystemFontOfSize:11], NSColorFromRGB(100, 116, 139));
    NSString *cTitle = [NSString stringWithFormat:@"%s — %s", m_activeCourseCode.c_str(), m_activeCourseName.c_str()];
    drawText(cTitle, NSMakeRect(sub1.origin.x + 16, sub1.origin.y + 34, midW - 32, 20), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    drawText(@"ASSIGNED LAB SECTION", NSMakeRect(sub1.origin.x + 16, sub1.origin.y + 70, midW - 32, 16), [NSFont boldSystemFontOfSize:11], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_activeSection.c_str()], NSMakeRect(sub1.origin.x + 16, sub1.origin.y + 90, midW - 32, 20), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    drawText(@"FACULTY INSTRUCTOR", NSMakeRect(sub1.origin.x + 16, sub1.origin.y + 126, midW - 32, 16), [NSFont boldSystemFontOfSize:11], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_activeFacultyName.c_str()], NSMakeRect(sub1.origin.x + 16, sub1.origin.y + 146, midW - 32, 20), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    // Column 2
    drawText(@"LABORATORY LOCATION", NSMakeRect(sub2.origin.x + 16, sub2.origin.y + 14, midW - 32, 16), [NSFont boldSystemFontOfSize:11], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_activeRoom.c_str()], NSMakeRect(sub2.origin.x + 16, sub2.origin.y + 34, midW - 32, 20), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    drawText(@"SCHEDULED TIMING WINDOW", NSMakeRect(sub2.origin.x + 16, sub2.origin.y + 70, midW - 32, 16), [NSFont boldSystemFontOfSize:11], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_activeTiming.c_str()], NSMakeRect(sub2.origin.x + 16, sub2.origin.y + 90, midW - 32, 20), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    drawText(@"SECURITY RESTRICTIONS", NSMakeRect(sub2.origin.x + 16, sub2.origin.y + 126, midW - 32, 16), [NSFont boldSystemFontOfSize:11], NSColorFromRGB(100, 116, 139));
    drawText(@"Active (App-Switch & Clipboard Monitored)", NSMakeRect(sub2.origin.x + 16, sub2.origin.y + 146, midW - 32, 20), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(220, 38, 38));

    // Interactive Hand-Raise Button
    NSRect btnHandRc = NSMakeRect(cardX + 30, cardY + 270, 300, 45);
    if (m_studentHandRaised) {
        drawButton(btnHandRc, @"✋ Hand Raised (Faculty Notified)", NSColorFromRGB(217, 119, 6), [NSColor whiteColor], [NSFont boldSystemFontOfSize:14], 8);
    } else {
        drawButton(btnHandRc, @"✋ Raise Hand / Ask Help", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:14], 8);
    }
}

- (void)renderStudentRulesTab:(CGFloat)width {
    CGFloat cardW = width - 80;
    CGFloat cardH = 370;
    CGFloat cardX = 40;
    CGFloat cardY = 125;

    NSRect cardRc = NSMakeRect(cardX, cardY, cardW, cardH);
    drawRoundedCard(cardRc, 16, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawText(@"Active Examination & Laboratory Security Policies", NSMakeRect(cardX + 30, cardY + 24, cardW - 60, 24), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));

    // Rule 1
    NSRect r1Rc = NSMakeRect(cardX + 30, cardY + 68, cardW - 60, 77);
    drawRoundedCard(r1Rc, 10, NSColorFromRGB(254, 242, 242), NSColorFromRGB(254, 202, 202), 1.0);
    drawText(@"RULE 1: Application Switch Lockdown During Active Session", NSMakeRect(cardX + 45, cardY + 80, cardW - 90, 20), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(185, 28, 28));
    drawText(@"Status: ACTIVE — Agent-side Alt+Tab and task-switching lock is monitored in real-time.", NSMakeRect(cardX + 45, cardY + 106, cardW - 90, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(127, 29, 29));

    // Rule 2
    NSRect r2Rc = NSMakeRect(cardX + 30, cardY + 160, cardW - 60, 77);
    drawRoundedCard(r2Rc, 10, NSColorFromRGB(254, 242, 242), NSColorFromRGB(254, 202, 202), 1.0);
    drawText(@"RULE 2: Cross-Application Clipboard Copy & Paste Restriction", NSMakeRect(cardX + 45, cardY + 172, cardW - 90, 20), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(185, 28, 28));
    drawText(@"Status: ACTIVE — Clipboard access is restricted to designated laboratory resources.", NSMakeRect(cardX + 45, cardY + 198, cardW - 90, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(127, 29, 29));

    drawText(@"ADDITIONAL SECURITY ENFORCEMENTS", NSMakeRect(cardX + 30, cardY + 260, 300, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"• USB Storage Devices: Blocked by KMS Workstation Daemon   • Network Filtering: Active", NSMakeRect(cardX + 30, cardY + 285, cardW - 60, 18), [NSFont systemFontOfSize:13], NSColorFromRGB(100, 116, 139));
}

- (void)renderStudentTelemetryTab:(CGFloat)width {
    drawText(@"Workstation Client Telemetry & Health Monitoring", NSMakeRect(40, 120, 450, 28), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));
    drawPill(NSMakeRect(width - 240, 120, 200, 26), @"LIVE TELEMETRY STREAM", NSColorFromRGB(220, 252, 231), NSColorFromRGB(22, 101, 52), [NSFont boldSystemFontOfSize:10]);

    drawMetricStatCard(NSMakeRect(40, 165, 260, 80), @"CPU UTILIZATION", @"12.4%", @"Active Monitoring", NSColorFromRGB(16, 185, 129), [NSFont boldSystemFontOfSize:18], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(320, 165, 260, 80), @"MEMORY USAGE", @"3.8 GB / 16.0 GB", @"Active Monitoring", NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:18], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(600, 165, 260, 80), @"NETWORK LATENCY", @"1.4 ms", @"Direct Campus Subnet", NSColorFromRGB(124, 58, 237), [NSFont boldSystemFontOfSize:18], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(880, 165, 260, 80), @"AGENT INTEGRITY", @"Verified", @"KMS Daemon Active", NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:18], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
}

// -------------------------------------------------------------------------------------------------
// Station Focus Modal
// -------------------------------------------------------------------------------------------------
- (void)renderFocusModal:(CGFloat)width height:(CGFloat)height {
    // Backdrop
    [[NSColor colorWithSRGBRed:0 green:0 blue:0 alpha:0.45] setFill];
    NSRectFill(self.bounds);

    CGFloat modalW = (width - 80 < 900) ? (width - 80) : 900;
    CGFloat modalH = (height - 80 < 620) ? (height - 80) : 620;
    CGFloat modalX = (width - modalW) / 2.0;
    CGFloat modalY = (height - modalH) / 2.0;

    NSRect modalRc = NSMakeRect(modalX, modalY, modalW, modalH);
    drawRoundedCard(modalRc, 16, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
    const auto& st = m_stations[m_focusStationIndex];

    // Modal Header
    NSString *headerTitle = [NSString stringWithFormat:@"🖥️ Workstation Monitor — %s (%s)", st.hostname.c_str(), st.studentReg.c_str()];
    drawText(headerTitle, NSMakeRect(modalX + 24, modalY + 18, modalW - 80, 26), [NSFont boldSystemFontOfSize:17], NSColorFromRGB(15, 23, 42));

    // Close button
    drawButton(NSMakeRect(modalX + modalW - 40, modalY + 14, 28, 28), @"✕", NSColorFromRGB(241, 245, 249), NSColorFromRGB(100, 116, 139), [NSFont boldSystemFontOfSize:14], 14);

    // Screen Preview Area
    NSRect screenRc = NSMakeRect(modalX + 24, modalY + 54, modalW - 48, modalH - 130);
    drawRoundedCard(screenRc, 10, NSColorFromRGB(15, 23, 42), nil, 0);

    if (st.isLocked) {
        drawText(@"🔒 WORKSTATION INPUT LOCKED BY FACULTY", screenRc, [NSFont boldSystemFontOfSize:16], NSColorFromRGB(239, 68, 68), NSTextAlignmentCenter);
    } else {
        bool rendered = false;
        KmsApiClient::ScreenFrameResult frameBuf;
        std::string fetchKey = st.deviceId;
        auto cachedOpt = kms::console::api::FrameRefreshManager::instance().getCachedFrame(fetchKey);
        if (cachedOpt && !cachedOpt->data.empty()) {
            frameBuf.data = cachedOpt->data;
            frameBuf.width = cachedOpt->width > 0 ? cachedOpt->width : 1280;
            frameBuf.height = cachedOpt->height > 0 ? cachedOpt->height : 720;
        }
        if (!frameBuf.data.empty()) {
            const uint8_t* p = frameBuf.data.data();
            size_t len = frameBuf.data.size();
            if (len >= 54 && p[0] == 'B' && p[1] == 'M') {
                NSData* bmpData = [NSData dataWithBytes:p length:len];
                NSImage* img = [[NSImage alloc] initWithData:bmpData];
                if (img) {
                    [img drawInRect:screenRc fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
                    rendered = true;
                }
            } else if (len >= static_cast<size_t>(frameBuf.width * frameBuf.height * 4)) {
                CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
                CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, p, frameBuf.width * frameBuf.height * 4, NULL);
                CGImageRef cgImg = CGImageCreate(
                    frameBuf.width, frameBuf.height, 8, 32, frameBuf.width * 4,
                    colorSpace, static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little) | static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst),
                    provider, NULL, false, kCGRenderingIntentDefault
                );
                if (cgImg) {
                    NSGraphicsContext* gc = [NSGraphicsContext currentContext];
                    CGContextRef ctx = [gc CGContext];
                    CGContextSaveGState(ctx);
                    NSRectClip(screenRc);
                    CGContextDrawImage(ctx, screenRc, cgImg);
                    CGContextRestoreGState(ctx);
                    CGImageRelease(cgImg);
                    rendered = true;
                }
                CGDataProviderRelease(provider);
                CGColorSpaceRelease(colorSpace);
            }
        }
        if (!rendered) {
            drawText(@"🖥️ Workstation Live Monitor Active", screenRc, [NSFont boldSystemFontOfSize:16], [NSColor whiteColor], NSTextAlignmentCenter);
        }
    }

    // Modal Action Toolbar
    CGFloat btnY = modalY + modalH - 58;
    NSString *lockTitle = st.isLocked ? @"🔓 Unlock Workstation" : @"🔒 Lock Workstation";
    NSColor *lockBg = st.isLocked ? NSColorFromRGB(16, 185, 129) : NSColorFromRGB(239, 68, 68);

    drawButton(NSMakeRect(modalX + 24, btnY, 170, 38), lockTitle, lockBg, [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(modalX + 204, btnY, 160, 38), m_isRemoteControlActive ? @"🛑 Release Takeover" : @"🎮 Remote Control", m_isRemoteControlActive ? NSColorFromRGB(217, 119, 6) : NSColorFromRGB(59, 130, 246), [NSColor whiteColor], [NSFont boldSystemFontOfSize:12], 8);
    drawButton(NSMakeRect(modalX + 374, btnY, 150, 38), @"💬 Send Message", NSColorFromRGB(13, 148, 136), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(modalX + 534, btnY, 150, 38), @"🌐 Launch URL", NSColorFromRGB(79, 70, 229), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(modalX + 694, btnY, 150, 38), @"⚡ Reboot Station", NSColorFromRGB(217, 119, 6), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
}

// -------------------------------------------------------------------------------------------------
// Mouse Event Handling (left + right takeover forwarding)
// -------------------------------------------------------------------------------------------------
- (void)rightMouseDown:(NSEvent *)event {
    NSString *devId = [self takeoverDeviceIdIfActive];
    if (devId) {
        NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
        CGFloat x = pt.x;
        CGFloat y = pt.y;
        CGFloat width = self.bounds.size.width;
        CGFloat height = self.bounds.size.height;
        CGFloat modalW = (width - 80 < 900) ? (width - 80) : 900;
        CGFloat modalH = (height - 80 < 620) ? (height - 80) : 620;
        CGFloat modalX = (width - modalW) / 2.0;
        CGFloat modalY = (height - modalH) / 2.0;
        CGFloat nsx = modalX + 24, nsy = modalY + 54, nsw = modalW - 48, nsh = modalH - 130;
        if (x >= nsx && x <= nsx + nsw && y >= nsy && y <= nsy + nsh && nsw > 0 && nsh > 0) {
            int nx = (int)((x - nsx) * 10000.0 / nsw);
            int ny = (int)((y - nsy) * 10000.0 / nsh);
            nx = std::max(0, std::min(10000, nx));
            ny = std::max(0, std::min(10000, ny));
            MacKmsApiClient *client = [MacKmsApiClient sharedClient];
            NSDictionary *move = @{@"kind": @"mouse_move", @"x": @(nx), @"y": @(ny)};
            [client sendRemoteInput:devId payload:move completion:^(BOOL success, NSString * _Nullable errorMessage) {
                (void)success; (void)errorMessage;
            }];
            NSDictionary *down = @{@"kind": @"mouse_button", @"button": @"right", @"state": @"down", @"x": @(nx), @"y": @(ny)};
            [client sendRemoteInput:devId payload:down completion:^(BOOL success, NSString * _Nullable errorMessage) {
                (void)success; (void)errorMessage;
                NSDictionary *up = @{@"kind": @"mouse_button", @"button": @"right", @"state": @"up", @"x": @(nx), @"y": @(ny)};
                [[MacKmsApiClient sharedClient] sendRemoteInput:devId payload:up completion:^(BOOL s2, NSString * _Nullable e2) {
                    (void)s2; (void)e2;
                }];
            }];
            return; // Swallow during takeover.
        }
    }
    [super rightMouseDown:event];
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
    CGFloat x = pt.x;
    CGFloat y = pt.y;
    CGFloat width = self.bounds.size.width;
    CGFloat height = self.bounds.size.height;

    if (!m_isAuthenticated) return;

    // Top Right Logout Button: [width - 120, width - 20], y: [10, 44]
    if (x >= width - 120 && x <= width - 20 && y >= 10 && y <= 44) {
        [self performLogout];
        return;
    }

    // Modal Interaction
    if (m_focusModalActive) {
        CGFloat modalW = (width - 80 < 900) ? (width - 80) : 900;
        CGFloat modalH = (height - 80 < 620) ? (height - 80) : 620;
        CGFloat modalX = (width - modalW) / 2.0;
        CGFloat modalY = (height - modalH) / 2.0;

        // Close Button
        if (x >= modalX + modalW - 40 && x <= modalX + modalW - 12 && y >= modalY + 14 && y <= modalY + 42) {
            // Phase 6: release any held remote button first so the agent
            // never keeps a stuck key/button after the view closes.
            if (m_isRemoteControlActive && m_focusStationIndex >= 0 &&
                m_focusStationIndex < static_cast<int>(m_stations.size())) {
                NSString *devId = [NSString stringWithUTF8String:m_stations[m_focusStationIndex].deviceId.c_str()];
                MacKmsApiClient *client = [MacKmsApiClient sharedClient];
                NSDictionary *up = @{@"kind": @"mouse_button", @"button": @"left", @"state": @"up", @"x": @(5000), @"y": @(5000)};
                [client sendRemoteInput:devId payload:up completion:^(BOOL success, NSString * _Nullable errorMessage) {
                    (void)success; (void)errorMessage;
                }];
            }
            if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                const std::string devId = m_stations[m_focusStationIndex].deviceId;
                if (!devId.empty()) {
                    std::thread([devId]() {
                        (void)KmsApiClient::instance().stopFocus(devId);
                    }).detach();
                }
            }
            m_focusModalActive = NO;
            m_isRemoteControlActive = NO;
            kms::console::api::FrameRefreshManager::instance().clearFocusedDevice();
            [self setNeedsDisplay:YES];
            return;
        }

        CGFloat btnY = modalY + modalH - 58;
        // Interactive Takeover: forward stream clicks to the agent via
        // POST /api/v1/devices/:id/input (normalized 0..10000).
        if (m_isRemoteControlActive) {
            CGFloat nsx = modalX + 24, nsy = modalY + 54, nsw = modalW - 48, nsh = modalH - 130;
            if (x >= nsx && x <= nsx + nsw && y >= nsy && y <= nsy + nsh && nsw > 0 && nsh > 0) {
                if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                    auto& st = m_stations[m_focusStationIndex];
                    if (!st.isLocked && !st.deviceId.empty()) {
                        int nx = (int)((x - nsx) * 10000.0 / nsw);
                        int ny = (int)((y - nsy) * 10000.0 / nsh);
                        nx = std::max(0, std::min(10000, nx));
                        ny = std::max(0, std::min(10000, ny));
                        NSString *devId = [NSString stringWithUTF8String:st.deviceId.c_str()];
                        MacKmsApiClient *client = [MacKmsApiClient sharedClient];
                        NSDictionary *move = @{@"kind": @"mouse_move", @"x": @(nx), @"y": @(ny)};
                        [client sendRemoteInput:devId payload:move completion:^(BOOL success, NSString * _Nullable errorMessage) {
                            (void)success; (void)errorMessage;
                        }];
                        NSDictionary *down = @{@"kind": @"mouse_button", @"button": @"left", @"state": @"down", @"x": @(nx), @"y": @(ny)};
                        [client sendRemoteInput:devId payload:down completion:^(BOOL success, NSString * _Nullable errorMessage) {
                            if (success) {
                                NSDictionary *up = @{@"kind": @"mouse_button", @"button": @"left", @"state": @"up", @"x": @(nx), @"y": @(ny)};
                                [[MacKmsApiClient sharedClient] sendRemoteInput:devId payload:up completion:^(BOOL s2, NSString * _Nullable e2) {
                                    (void)s2; (void)e2;
                                }];
                            } else {
                                self->m_isRemoteControlActive = NO;
                                NSAlert *al = [[NSAlert alloc] init];
                                [al setMessageText:@"Takeover Blocked"];
                                [al setInformativeText:errorMessage ? errorMessage : @"Server rejected remote input (policy or permissions)."];
                                [al addButtonWithTitle:@"OK"];
                                if (self.window) {
                                    [al beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse returnCode) {
                                        (void)returnCode;
                                    }];
                                }
                                [self setNeedsDisplay:YES];
                            }
                        }];
                    }
                }
                return;
            }
        }
        // Lock / Unlock
        if (x >= modalX + 24 && x <= modalX + 194 && y >= btnY && y <= btnY + 38) {
            if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                auto& st = m_stations[m_focusStationIndex];
                NSString *devId = [NSString stringWithUTF8String:st.deviceId.c_str()];
                if (st.isLocked) {
                    [[MacKmsApiClient sharedClient] unlockDevice:devId completion:^(BOOL success, NSString * _Nullable errorMessage) {
                        (void)errorMessage;
                        if (success) [self refreshData];
                    }];
                } else {
                    [[MacKmsApiClient sharedClient] lockDevice:devId completion:^(BOOL success, NSString * _Nullable errorMessage) {
                        (void)errorMessage;
                        if (success) [self refreshData];
                    }];
                }
            }
            return;
        }

        // Remote Takeover / Interactive Control (toggle with server probe)
        if (x >= modalX + 204 && x <= modalX + 364 && y >= btnY && y <= btnY + 38) {
            if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                auto& st = m_stations[m_focusStationIndex];
                if (!m_isRemoteControlActive) {
                    if (st.deviceId.empty() || st.isLocked) {
                        NSAlert *al = [[NSAlert alloc] init];
                        [al setMessageText:@"Takeover Unavailable"];
                        [al setInformativeText:@"Workstation must be online and unlocked for takeover."];
                        [al addButtonWithTitle:@"OK"];
                        if (self.window) {
                            [al beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse returnCode) {
                                (void)returnCode;
                            }];
                        }
                        return;
                    }
                    NSString *devId = [NSString stringWithUTF8String:st.deviceId.c_str()];
                    NSDictionary *probe = @{@"kind": @"mouse_move", @"x": @(5000), @"y": @(5000)};
                    [[MacKmsApiClient sharedClient] sendRemoteInput:devId payload:probe completion:^(BOOL success, NSString * _Nullable errorMessage) {
                        if (success) {
                            self->m_isRemoteControlActive = YES;
                            [self.window makeFirstResponder:self];
                            NSAlert *al = [[NSAlert alloc] init];
                            [al setMessageText:@"Interactive Takeover Active"];
                            [al setInformativeText:@"Clicks inside the stream are forwarded to the agent. Click the button again to release."];
                            [al addButtonWithTitle:@"OK"];
                            if (self.window) {
                                [al beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse returnCode) {
                                    (void)returnCode;
                                }];
                            }
                        } else {
                            NSAlert *al = [[NSAlert alloc] init];
                            [al setMessageText:@"Takeover Blocked"];
                            [al setInformativeText:errorMessage ? errorMessage : @"Server rejected remote input."];
                            [al addButtonWithTitle:@"OK"];
                            if (self.window) {
                                [al beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse returnCode) {
                                    (void)returnCode;
                                }];
                            }
                        }
                        [self setNeedsDisplay:YES];
                    }];
                } else {
                    m_isRemoteControlActive = NO;
                    NSAlert *al = [[NSAlert alloc] init];
                    [al setMessageText:@"Takeover Released"];
                    [al setInformativeText:@"Workstation returned to standard monitoring mode."];
                    [al addButtonWithTitle:@"OK"];
                    if (self.window) {
                        [al beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse returnCode) {
                            (void)returnCode;
                        }];
                    }
                    [self setNeedsDisplay:YES];
                }
            }
            return;
        }

        // Send Message
        if (x >= modalX + 374 && x <= modalX + 524 && y >= btnY && y <= btnY + 38) {
            [self promptVeyonSendMessage:m_focusStationIndex];
            return;
        }

        // Launch URL
        if (x >= modalX + 534 && x <= modalX + 684 && y >= btnY && y <= btnY + 38) {
            [self promptVeyonOpenUrl:m_focusStationIndex];
            return;
        }

        // Reboot Station
        if (x >= modalX + 694 && x <= modalX + 844 && y >= btnY && y <= btnY + 38) {
            [self promptVeyonPowerAction:m_focusStationIndex];
            return;
        }

        return; // Absorb click inside modal
    }

    // Sub Navigation Tabs: y in [54, 102]
    if (y >= 54 && y <= 102) {
        if (m_userRole == kms::core::UserRole::Admin) {
            CGFloat tabW = 175;
            int tabIdx = (x - 20) / tabW;
            if (tabIdx >= 0 && tabIdx <= 5) {
                m_activeAdminTab = static_cast<AdminTab>(tabIdx);
                [self refreshData];
                [self setNeedsDisplay:YES];
                return;
            }
        } else if (m_userRole == kms::core::UserRole::Faculty) {
            CGFloat tabW = 175;
            int tabIdx = (x - 20) / tabW;
            if (tabIdx >= 0 && tabIdx <= 5) {
                m_activeFacultyTab = static_cast<FacultyTab>(tabIdx);
                [self refreshData];
                [self setNeedsDisplay:YES];
                return;
            }
        } else if (m_userRole == kms::core::UserRole::Student) {
            CGFloat tabW = 195;
            int tabIdx = (x - 20) / tabW;
            if (tabIdx >= 0 && tabIdx <= 3) {
                m_activeStudentTab = static_cast<StudentTab>(tabIdx);
                [self refreshData];
                [self setNeedsDisplay:YES];
                return;
            }
        }
    }

    // Role-specific Button Actions
    if (m_userRole == kms::core::UserRole::Admin) {
        if (m_activeAdminTab == AdminTab::FacultyData) {
            if (x >= 20 && x <= 180 && y >= 115 && y <= 151) {
                [self promptAddFacultyModal];
                return;
            }
            if (x >= 190 && x <= 400 && y >= 115 && y <= 151) {
                [self promptBulkImportFacultyModal];
                return;
            }
            std::vector<UiUserRecord> faculties;
            for (const auto& u : m_adminUsers) {
                if (u.role == "Faculty") faculties.push_back(u);
            }
            CGFloat rowY = 165 + 38;
            for (size_t i = 0; i < faculties.size(); ++i) {
                if (y >= rowY && y <= rowY + 36) {
                    if (x >= width - 200 && x <= width - 115) {
                        [self promptEditFacultyModal:faculties[i]];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteFacultyModal:faculties[i]];
                        return;
                    }
                }
                rowY += 36;
            }
        } else if (m_activeAdminTab == AdminTab::StudentData) {
            if (x >= 20 && x <= 180 && y >= 115 && y <= 151) {
                [self promptAddStudentModal];
                return;
            }
            if (x >= 190 && x <= 400 && y >= 115 && y <= 151) {
                [self promptBulkImportStudentModal];
                return;
            }
            std::vector<UiUserRecord> students;
            for (const auto& u : m_adminUsers) {
                if (u.role == "Student") students.push_back(u);
            }
            CGFloat rowY = 165 + 38;
            for (size_t i = 0; i < students.size(); ++i) {
                if (y >= rowY && y <= rowY + 36) {
                    if (x >= width - 200 && x <= width - 115) {
                        [self promptEditStudentModal:students[i]];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteStudentModal:students[i]];
                        return;
                    }
                }
                rowY += 36;
            }
        } else if (m_activeAdminTab == AdminTab::Classes) {
            if (x >= 20 && x <= 170 && y >= 115 && y <= 151) {
                [self promptCreateClassModal];
                return;
            }
            if (x >= 180 && x <= 340 && y >= 115 && y <= 151) {
                [self promptAssignFacultyModal];
                return;
            }
            if (x >= 350 && x <= 520 && y >= 115 && y <= 151) {
                [self promptAssignStudentModal];
                return;
            }
            CGFloat rowY = 165 + 38;
            for (size_t i = 0; i < m_adminClasses.size(); ++i) {
                if (y >= rowY && y <= rowY + 40) {
                    if (x >= width - 200 && x <= width - 115) {
                        [self promptEditClassModal:m_adminClasses[i]];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteClassModal:m_adminClasses[i]];
                        return;
                    }
                }
                rowY += 40;
            }
        } else if (m_activeAdminTab == AdminTab::DeviceRegistry) {
            CGFloat rowY = 158 + 38;
            for (size_t i = 0; i < m_stations.size(); ++i) {
                if (y >= rowY && y <= rowY + 36) {
                    if (x >= width - 200 && x <= width - 115) {
                        [self promptEditDeviceModal:m_stations[i]];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteDeviceModal:m_stations[i]];
                        return;
                    }
                }
                rowY += 36;
            }
        } else if (m_activeAdminTab == AdminTab::Profile) {
            CGFloat cardW = 680;
            CGFloat cardH = 410;
            CGFloat cardX = (width - cardW) / 2.0;
            CGFloat cardY = 125;
            if (x >= cardX + 24 && x <= cardX + 224 && y >= cardY + cardH - 58 && y <= cardY + cardH - 20) {
                [self promptChangePasswordModal];
                return;
            }
        }
    } else if (m_userRole == kms::core::UserRole::Faculty) {
        if (m_activeFacultyTab == FacultyTab::LiveGrid) {
            if (x >= 20 && x <= 150 && y >= 112 && y <= 146) [self promptVeyonLockAll];
            else if (x >= 160 && x <= 290 && y >= 112 && y <= 146) [self promptVeyonUnlockAll];
            else if (x >= 300 && x <= 430 && y >= 112 && y <= 146) [self promptBroadcastModal];
            else if (x >= 440 && x <= 580 && y >= 112 && y <= 146) [self promptVeyonEnforceRules];
            else if (x >= 590 && x <= 730 && y >= 112 && y <= 146) [self promptVeyonSendMessage:-1];
            else if (x >= 740 && x <= 870 && y >= 112 && y <= 146) [self promptVeyonOpenUrl:-1];
            else if (x >= 880 && x <= 1010 && y >= 112 && y <= 146) [self promptVeyonPowerAction:-1];

            // Click on Station Card -> Opens Focus Modal
            for (size_t i = 0; i < m_stations.size(); ++i) {
                if (NSPointInRect(pt, m_stations[i].cardRect)) {
                    m_focusStationIndex = static_cast<int>(i);
                    m_focusModalActive = YES;
                    kms::console::api::FrameRefreshManager::instance().setFocusedDevice(m_stations[i].deviceId);
                    // Authorise the focus session server-side (one per faculty)
                    // so HD focus capture is enabled for this workstation.
                    if (!m_stations[i].deviceId.empty()) {
                        const std::string devId = m_stations[i].deviceId;
                        std::thread([devId]() {
                            (void)KmsApiClient::instance().startFocus(devId,
                                kms::core::constants::FOCUS_WIDTH_DEFAULT,
                                kms::core::constants::FOCUS_HEIGHT_DEFAULT,
                                kms::core::constants::FOCUS_FPS_DEFAULT);
                        }).detach();
                    }
                    [self setNeedsDisplay:YES];
                    return;
                }
            }
        } else if (m_activeFacultyTab == FacultyTab::ClassSectionTiming) {
            if (x >= 44 && x <= 264 && y >= 415 && y <= 453) [self promptConfigureSectionTimingModal];
            else if (x >= 280 && x <= 520 && y >= 415 && y <= 453) [self promptStartSession];
        } else if (m_activeFacultyTab == FacultyTab::StudentManagement) {
            if (x >= 20 && x <= 180 && y >= 115 && y <= 151) [self promptAddStudentModal];
            else if (x >= 190 && x <= 400 && y >= 115 && y <= 151) [self promptBulkImportStudentModal];
        } else if (m_activeFacultyTab == FacultyTab::RemoteControls) {
            if (x >= 20 && x <= 200 && y >= 170 && y <= 218) [self promptVeyonLockAll];
            else if (x >= 215 && x <= 395 && y >= 170 && y <= 218) [self promptVeyonUnlockAll];
            else if (x >= 410 && x <= 610 && y >= 170 && y <= 218) [self promptVeyonEnforceRules];
            else if (x >= 20 && x <= 200 && y >= 235 && y <= 283) [self promptVeyonSendMessage:-1];
            else if (x >= 215 && x <= 395 && y >= 235 && y <= 283) [self promptVeyonOpenUrl:-1];
            else if (x >= 410 && x <= 610 && y >= 235 && y <= 283) [self promptVeyonPowerAction:-1];
        } else if (m_activeFacultyTab == FacultyTab::HandRaises) {
            if (m_studentHandRaised && x >= width - 180 && x <= width - 40 && y >= 178 && y <= 214) {
                m_studentHandRaised = NO;
                [self refreshData];
                [self setNeedsDisplay:YES];
            }
        } else if (m_activeFacultyTab == FacultyTab::Profile) {
            CGFloat cardW = 680;
            CGFloat cardH = 380;
            CGFloat cardX = (width - cardW) / 2.0;
            CGFloat cardY = 125;
            if (x >= cardX + 24 && x <= cardX + 224 && y >= cardY + cardH - 58 && y <= cardY + cardH - 20) {
                [self promptChangePasswordModal];
                return;
            }
        }
    } else if (m_userRole == kms::core::UserRole::Student) {
        if (m_activeStudentTab == StudentTab::ActiveSession) {
            if (x >= 70 && x <= 370 && y >= 395 && y <= 440) {
                BOOL newRaised = !m_studentHandRaised;
                [[MacKmsApiClient sharedClient] setStudentHandRaised:newRaised completion:^(BOOL success, NSString * _Nullable errorMessage) {
                    (void)errorMessage;
                    if (success) {
                        self->m_studentHandRaised = newRaised;
                        [self setNeedsDisplay:YES];
                    }
                }];
            }
        } else if (m_activeStudentTab == StudentTab::Profile) {
            CGFloat cardW = 680;
            CGFloat cardH = 380;
            CGFloat cardX = (width - cardW) / 2.0;
            CGFloat cardY = 125;
            if (x >= cardX + 24 && x <= cardX + 224 && y >= cardY + cardH - 58 && y <= cardY + cardH - 20) {
                [self promptChangePasswordModal];
                return;
            }
        }
    }
}

// -------------------------------------------------------------------------------------------------
// Modal Dialogs & Authoritative API Integration
// -------------------------------------------------------------------------------------------------
- (void)promptAddFacultyModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Add Faculty Instructor"];
    [alert setInformativeText:@"Enter details for the new Karunya faculty member:"];
    [alert addButtonWithTitle:@"Add Faculty"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 110)];
    NSTextField *mail = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 75, 320, 24)];
    [mail setPlaceholderString:@"faculty.name@karunya.edu"];
    NSTextField *name = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 40, 320, 24)];
    [name setPlaceholderString:@"Faculty Instructor Full Name"];
    NSSecureTextField *pwd = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 5, 320, 24)];
    [pwd setPlaceholderString:@"Initial Password"];

    [acc addSubview:mail];
    [acc addSubview:name];
    [acc addSubview:pwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *sMail = [[mail stringValue] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        NSString *sName = [name stringValue];
        NSString *sPwd = [pwd stringValue];

        // Phase 5: client-side validation mirrors the server (format +
        // strength) so obvious mistakes never reach the network.
        NSString *validation = nil;
        if ([sMail rangeOfString:@"@"].location == NSNotFound || [sMail rangeOfString:@"."].location == NSNotFound) {
            validation = @"Please enter a valid Karunya Mail Address.";
        } else if (sPwd.length < 8) {
            validation = @"Password must be at least 8 characters long.";
        }
        if (validation) {
            NSAlert *verr = [[NSAlert alloc] init];
            [verr setMessageText:@"Validation Error"];
            [verr setInformativeText:validation];
            [verr runModal];
            return;
        }
        {
            NSDictionary *userDict = @{
                @"email": sMail,
                @"fullName": (sName.length > 0 ? sName : sMail),
                @"role": @"Faculty",
                @"initialPassword": sPwd
            };

            [[MacKmsApiClient sharedClient] createUser:userDict completion:^(BOOL success, NSDictionary * _Nullable createdUser, NSString * _Nullable errorMessage) {
                (void)createdUser;
                if (success) {
                    [self refreshData];
                } else {
                    // Phase 5: a conflict means our snapshot lost a race —
                    // refresh so the retry runs against current data.
                    if ((errorMessage && [errorMessage rangeOfString:@"already exists" options:NSCaseInsensitiveSearch].location != NSNotFound) ||
                        (errorMessage && [errorMessage rangeOfString:@"Conflict" options:NSCaseInsensitiveSearch].location != NSNotFound)) {
                        [self refreshData];
                    }
                    NSAlert *err = [[NSAlert alloc] init];
                    [err setMessageText:@"Failed to Add Faculty"];
                    [err setInformativeText:errorMessage ? errorMessage : @"API error creating faculty member."];
                    [err runModal];
                }
            }];
        }
    }
}

- (void)promptEditFacultyModal:(const UiUserRecord &)u {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Edit Faculty Member Details"];
    [alert setInformativeText:@"Update details for the Karunya faculty member:"];
    [alert addButtonWithTitle:@"Save Changes"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 160)];

    NSTextField *lblEmail = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 130, 380, 20)];
    [lblEmail setStringValue:[NSString stringWithFormat:@"Karunya Mail: %s (Read-Only)", u.email.c_str()]];
    [lblEmail setBezeled:NO];
    [lblEmail setDrawsBackground:NO];
    [lblEmail setEditable:NO];
    [lblEmail setFont:[NSFont boldSystemFontOfSize:12]];
    [acc addSubview:lblEmail];

    NSTextField *tfName = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 98, 380, 26)];
    [tfName setStringValue:[NSString stringWithUTF8String:u.fullName.c_str()]];
    [tfName setPlaceholderString:@"Course Coordinator / Full Name"];
    [acc addSubview:tfName];

    NSTextField *tfDept = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 66, 380, 26)];
    std::string dpt = u.department.empty() ? "Computer Science & Engineering" : u.department;
    [tfDept setStringValue:[NSString stringWithUTF8String:dpt.c_str()]];
    [tfDept setPlaceholderString:@"Department"];
    [acc addSubview:tfDept];

    NSTextField *tfClass = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 34, 380, 26)];
    [tfClass setStringValue:[NSString stringWithUTF8String:u.assignedClassName.c_str()]];
    [tfClass setPlaceholderString:@"Assigned Class / Section"];
    [acc addSubview:tfClass];

    NSSecureTextField *tfPass = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 2, 380, 26)];
    [tfPass setPlaceholderString:@"New Password (leave blank to keep current)"];
    [acc addSubview:tfPass];

    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSMutableDictionary *dict = [NSMutableDictionary dictionary];
        if (tfName.stringValue.length > 0) {
            dict[@"fullName"] = tfName.stringValue;
            dict[@"courseCoordinator"] = tfName.stringValue;
        }
        if (tfDept.stringValue.length > 0) dict[@"department"] = tfDept.stringValue;
        if (tfClass.stringValue.length > 0) dict[@"assignedClassName"] = tfClass.stringValue;
        if (tfPass.stringValue.length > 0) dict[@"initialPassword"] = tfPass.stringValue;

        NSString *userId = [NSString stringWithUTF8String:u.userId.c_str()];
        [[MacKmsApiClient sharedClient] updateUser:userId data:dict completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                [self refreshData];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Update Faculty"];
                [err setInformativeText:errorMessage ? errorMessage : @"Error updating faculty details."];
                [err runModal];
            }
        }];
    }
}

- (void)promptDeleteFacultyModal:(const UiUserRecord &)u {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Delete Faculty Member"];
    [alert setInformativeText:[NSString stringWithFormat:@"Are you sure you want to permanently delete faculty member %@ (%@)? This action cannot be undone.",
                               [NSString stringWithUTF8String:u.fullName.c_str()], [NSString stringWithUTF8String:u.email.c_str()]]];
    [alert addButtonWithTitle:@"Delete"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleCritical];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *userId = [NSString stringWithUTF8String:u.userId.c_str()];
        [[MacKmsApiClient sharedClient] deleteUser:userId completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                [self refreshData];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Delete Faculty"];
                [err setInformativeText:errorMessage ? errorMessage : @"Error deleting faculty member."];
                [err runModal];
            }
        }];
    }
}

- (void)promptEditStudentModal:(const UiUserRecord &)u {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Edit Student Enrollment Details"];
    [alert setInformativeText:@"Update enrollment, IP, and MAC bindings:"];
    [alert addButtonWithTitle:@"Save Changes"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 200)];

    NSTextField *lblEmail = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 172, 380, 20)];
    [lblEmail setStringValue:[NSString stringWithFormat:@"Karunya Mail: %s (Read-Only)", u.email.c_str()]];
    [lblEmail setBezeled:NO];
    [lblEmail setDrawsBackground:NO];
    [lblEmail setEditable:NO];
    [lblEmail setFont:[NSFont boldSystemFontOfSize:12]];
    [acc addSubview:lblEmail];

    NSTextField *tfReg = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 140, 380, 26)];
    [tfReg setStringValue:[NSString stringWithUTF8String:u.registrationNumber.c_str()]];
    [tfReg setPlaceholderString:@"Register Number / Seat"];
    [acc addSubview:tfReg];

    NSTextField *tfName = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 108, 380, 26)];
    [tfName setStringValue:[NSString stringWithUTF8String:u.fullName.c_str()]];
    [tfName setPlaceholderString:@"Student Full Name"];
    [acc addSubview:tfName];

    NSTextField *tfClass = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 76, 380, 26)];
    [tfClass setStringValue:[NSString stringWithUTF8String:u.assignedClassName.c_str()]];
    [tfClass setPlaceholderString:@"Assigned Class / Section"];
    [acc addSubview:tfClass];

    NSTextField *tfMac = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 44, 380, 26)];
    [tfMac setStringValue:[NSString stringWithUTF8String:u.macAddress.c_str()]];
    [tfMac setPlaceholderString:@"Hardware MAC Address"];
    [acc addSubview:tfMac];

    NSTextField *tfIp = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 12, 380, 26)];
    [tfIp setStringValue:[NSString stringWithUTF8String:u.ipOrHostname.c_str()]];
    [tfIp setPlaceholderString:@"Static IP Address / Hostname"];
    [acc addSubview:tfIp];

    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSMutableDictionary *dict = [NSMutableDictionary dictionary];
        if (tfReg.stringValue.length > 0) dict[@"registrationNumber"] = tfReg.stringValue;
        if (tfName.stringValue.length > 0) dict[@"fullName"] = tfName.stringValue;
        if (tfClass.stringValue.length > 0) dict[@"assignedClassName"] = tfClass.stringValue;
        if (tfMac.stringValue.length > 0) dict[@"macAddress"] = tfMac.stringValue;
        if (tfIp.stringValue.length > 0) dict[@"ipOrHostname"] = tfIp.stringValue;

        NSString *userId = [NSString stringWithUTF8String:u.userId.c_str()];
        [[MacKmsApiClient sharedClient] updateUser:userId data:dict completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                [self refreshData];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Update Student"];
                [err setInformativeText:errorMessage ? errorMessage : @"Error updating student."];
                [err runModal];
            }
        }];
    }
}

- (void)promptDeleteStudentModal:(const UiUserRecord &)u {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Delete Student Record"];
    [alert setInformativeText:[NSString stringWithFormat:@"Are you sure you want to permanently delete student %@ (%@)?",
                               [NSString stringWithUTF8String:u.fullName.c_str()], [NSString stringWithUTF8String:u.email.c_str()]]];
    [alert addButtonWithTitle:@"Delete"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleCritical];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *userId = [NSString stringWithUTF8String:u.userId.c_str()];
        [[MacKmsApiClient sharedClient] deleteUser:userId completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                [self refreshData];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Delete Student"];
                [err setInformativeText:errorMessage ? errorMessage : @"Error deleting student."];
                [err runModal];
            }
        }];
    }
}

- (void)promptAssignFacultyModal {
    if (m_adminClasses.empty()) {
        NSAlert *al = [[NSAlert alloc] init];
        [al setMessageText:@"Assign Faculty"];
        [al setInformativeText:@"No classes available. Create a class first."];
        [al runModal];
        return;
    }

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Assign Faculty to Class"];
    [alert setInformativeText:@"Select class and enter faculty member email:"];
    [alert addButtonWithTitle:@"Assign"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 360, 80)];

    NSPopUpButton *pop = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 45, 360, 26) pullsDown:NO];
    for (const auto& c : m_adminClasses) {
        NSString *title = [NSString stringWithFormat:@"%s - %s (%s)", c.courseCode.c_str(), c.courseName.c_str(), c.section.c_str()];
        [pop addItemWithTitle:title];
    }
    [acc addSubview:pop];

    NSTextField *facMail = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 10, 360, 26)];
    [facMail setPlaceholderString:@"faculty@karunya.edu"];
    [acc addSubview:facMail];

    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSInteger idx = [pop indexOfSelectedItem];
        if (idx >= 0 && idx < static_cast<NSInteger>(m_adminClasses.size()) && facMail.stringValue.length > 0) {
            NSString *classId = [NSString stringWithUTF8String:m_adminClasses[idx].classId.c_str()];
            NSDictionary *data = @{ @"assignedFacultyEmail": facMail.stringValue };
            [[MacKmsApiClient sharedClient] updateClass:classId data:data completion:^(BOOL success, NSString * _Nullable errorMessage) {
                if (success) {
                    [self refreshData];
                } else {
                    NSAlert *err = [[NSAlert alloc] init];
                    [err setMessageText:@"Failed to Assign Faculty"];
                    [err setInformativeText:errorMessage ? errorMessage : @"Error assigning faculty."];
                    [err runModal];
                }
            }];
        }
    }
}

- (void)promptAssignStudentModal {
    if (m_adminClasses.empty()) {
        NSAlert *al = [[NSAlert alloc] init];
        [al setMessageText:@"Assign Students"];
        [al setInformativeText:@"No classes available. Create a class first."];
        [al runModal];
        return;
    }

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Assign Students to Class"];
    [alert setInformativeText:@"Select class and enter student email or registration number:"];
    [alert addButtonWithTitle:@"Enroll"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 360, 80)];

    NSPopUpButton *pop = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 45, 360, 26) pullsDown:NO];
    for (const auto& c : m_adminClasses) {
        NSString *title = [NSString stringWithFormat:@"%s - %s (%s)", c.courseCode.c_str(), c.courseName.c_str(), c.section.c_str()];
        [pop addItemWithTitle:title];
    }
    [acc addSubview:pop];

    NSTextField *studInput = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 10, 360, 26)];
    [studInput setPlaceholderString:@"student@karunya.edu or Register No"];
    [acc addSubview:studInput];

    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSInteger idx = [pop indexOfSelectedItem];
        if (idx >= 0 && idx < static_cast<NSInteger>(m_adminClasses.size()) && studInput.stringValue.length > 0) {
            for (const auto& u : m_adminUsers) {
                if (u.role == "Student" && ([studInput.stringValue isEqualToString:[NSString stringWithUTF8String:u.email.c_str()]] ||
                                           [studInput.stringValue isEqualToString:[NSString stringWithUTF8String:u.registrationNumber.c_str()]])) {
                    NSString *userId = [NSString stringWithUTF8String:u.userId.c_str()];
                    NSString *clsName = [NSString stringWithFormat:@"%s %s", m_adminClasses[idx].courseCode.c_str(), m_adminClasses[idx].section.c_str()];
                    [[MacKmsApiClient sharedClient] updateUser:userId data:@{@"assignedClassName": clsName} completion:^(BOOL success, NSString * _Nullable errorMessage) {
                        (void)errorMessage;
                        if (success) [self refreshData];
                    }];
                    break;
                }
            }
        }
    }
}

- (void)promptEditClassModal:(const UiClassRecord &)c {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Edit Academic Class & Lab Module"];
    [alert setInformativeText:@"Modify course details, timing, and room:"];
    [alert addButtonWithTitle:@"Save Changes"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 180)];

    NSTextField *lblCode = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 150, 380, 20)];
    [lblCode setStringValue:[NSString stringWithFormat:@"Course Code: %s (Read-Only)", c.courseCode.c_str()]];
    [lblCode setBezeled:NO];
    [lblCode setDrawsBackground:NO];
    [lblCode setEditable:NO];
    [lblCode setFont:[NSFont boldSystemFontOfSize:12]];
    [acc addSubview:lblCode];

    NSTextField *tfName = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 118, 380, 26)];
    [tfName setStringValue:[NSString stringWithUTF8String:c.courseName.c_str()]];
    [tfName setPlaceholderString:@"Course / Module Name"];
    [acc addSubview:tfName];

    NSTextField *tfSec = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 86, 380, 26)];
    [tfSec setStringValue:[NSString stringWithUTF8String:c.section.c_str()]];
    [tfSec setPlaceholderString:@"Section (e.g. A, B, CS-01)"];
    [acc addSubview:tfSec];

    NSTextField *tfRoom = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 54, 380, 26)];
    [tfRoom setStringValue:[NSString stringWithUTF8String:c.labRoom.c_str()]];
    [tfRoom setPlaceholderString:@"Lab Room (e.g. CSE-Lab-1)"];
    [acc addSubview:tfRoom];

    NSTextField *tfTiming = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 22, 380, 26)];
    [tfTiming setStringValue:[NSString stringWithUTF8String:c.scheduleTiming.c_str()]];
    [tfTiming setPlaceholderString:@"Schedule Timing (e.g. Mon 09:00 - 11:00)"];
    [acc addSubview:tfTiming];

    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSMutableDictionary *dict = [NSMutableDictionary dictionary];
        if (tfName.stringValue.length > 0) dict[@"courseName"] = tfName.stringValue;
        if (tfSec.stringValue.length > 0) dict[@"section"] = tfSec.stringValue;
        if (tfRoom.stringValue.length > 0) dict[@"labRoom"] = tfRoom.stringValue;
        if (tfTiming.stringValue.length > 0) dict[@"scheduleTiming"] = tfTiming.stringValue;

        NSString *classId = [NSString stringWithUTF8String:c.classId.c_str()];
        [[MacKmsApiClient sharedClient] updateClass:classId data:dict completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                [self refreshData];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Update Class"];
                [err setInformativeText:errorMessage ? errorMessage : @"Error updating class."];
                [err runModal];
            }
        }];
    }
}

- (void)promptDeleteClassModal:(const UiClassRecord &)c {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Delete Academic Class"];
    [alert setInformativeText:[NSString stringWithFormat:@"Are you sure you want to permanently delete class %s (%s)?",
                               c.courseCode.c_str(), c.courseName.c_str()]];
    [alert addButtonWithTitle:@"Delete"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleCritical];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *classId = [NSString stringWithUTF8String:c.classId.c_str()];
        [[MacKmsApiClient sharedClient] deleteClass:classId completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                [self refreshData];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Delete Class"];
                [err setInformativeText:errorMessage ? errorMessage : @"Error deleting class."];
                [err runModal];
            }
        }];
    }
}

- (void)promptEditDeviceModal:(const UiStationCard &)st {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Edit Workstation Details"];
    [alert setInformativeText:[NSString stringWithFormat:@"Workstation: %s (%s)", st.hostname.c_str(), st.ipAddress.c_str()]];
    [alert addButtonWithTitle:st.isLocked ? @"Unlock Station" : @"Lock Station"];
    [alert addButtonWithTitle:@"Cancel"];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *devId = [NSString stringWithUTF8String:st.deviceId.c_str()];
        if (st.isLocked) {
            [[MacKmsApiClient sharedClient] unlockDevice:devId completion:^(BOOL success, NSString * _Nullable errorMessage) {
                (void)errorMessage;
                if (success) [self refreshData];
            }];
        } else {
            [[MacKmsApiClient sharedClient] lockDevice:devId completion:^(BOOL success, NSString * _Nullable errorMessage) {
                (void)errorMessage;
                if (success) [self refreshData];
            }];
        }
    }
}

- (void)promptDeleteDeviceModal:(const UiStationCard &)st {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Unregister Workstation"];
    [alert setInformativeText:[NSString stringWithFormat:@"Are you sure you want to remove workstation '%s' (%s) from the campus registry?",
                               st.hostname.c_str(), st.ipAddress.c_str()]];
    [alert addButtonWithTitle:@"Unregister"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleCritical];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *devId = [NSString stringWithUTF8String:st.deviceId.c_str()];
        [[MacKmsApiClient sharedClient] deleteDevice:devId completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                [self refreshData];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Remove Workstation"];
                [err setInformativeText:errorMessage ? errorMessage : @"Error removing workstation."];
                [err runModal];
            }
        }];
    }
}

- (void)promptAddStudentModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Add Student Workstation User"];
    [alert setInformativeText:@"Enter details for student enrollment:"];
    [alert addButtonWithTitle:@"Add Student"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 140)];
    NSTextField *reg = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 105, 320, 24)];
    [reg setPlaceholderString:@"Register No (e.g. URK23CS101)"];
    NSTextField *name = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 72, 320, 24)];
    [name setPlaceholderString:@"Student Full Name"];
    NSTextField *mail = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 38, 320, 24)];
    [mail setPlaceholderString:@"student@karunya.edu"];
    NSSecureTextField *pwd = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 5, 320, 24)];
    [pwd setPlaceholderString:@"Initial Password"];

    [acc addSubview:reg];
    [acc addSubview:name];
    [acc addSubview:mail];
    [acc addSubview:pwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *sReg = [[reg stringValue] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        NSString *sName = [name stringValue];
        NSString *sMail = [[mail stringValue] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        NSString *sPwd = [pwd stringValue];

        // Phase 5: client-side validation mirrors the server.
        NSString *validation = nil;
        if ([sMail rangeOfString:@"@"].location == NSNotFound || [sMail rangeOfString:@"."].location == NSNotFound) {
            validation = @"Please enter a valid Karunya Mail Address.";
        } else if (sReg.length == 0) {
            validation = @"Register No is required.";
        } else if (sPwd.length < 8) {
            validation = @"Password must be at least 8 characters long.";
        }
        if (validation) {
            NSAlert *verr = [[NSAlert alloc] init];
            [verr setMessageText:@"Validation Error"];
            [verr setInformativeText:validation];
            [verr runModal];
            return;
        }
        {
            NSDictionary *userDict = @{
                @"email": sMail,
                @"fullName": (sName.length > 0 ? sName : sMail),
                @"registrationNumber": (sReg.length > 0 ? sReg : @""),
                @"role": @"Student",
                @"initialPassword": sPwd
            };

            [[MacKmsApiClient sharedClient] createUser:userDict completion:^(BOOL success, NSDictionary * _Nullable createdUser, NSString * _Nullable errorMessage) {
                (void)createdUser;
                if (success) {
                    [self refreshData];
                } else {
                    if ((errorMessage && [errorMessage rangeOfString:@"already exists" options:NSCaseInsensitiveSearch].location != NSNotFound) ||
                        (errorMessage && [errorMessage rangeOfString:@"Conflict" options:NSCaseInsensitiveSearch].location != NSNotFound)) {
                        [self refreshData];
                    }
                    NSAlert *err = [[NSAlert alloc] init];
                    [err setMessageText:@"Failed to Add Student"];
                    [err setInformativeText:errorMessage ? errorMessage : @"API error creating student user."];
                    [err runModal];
                }
            }];
        }
    }
}

- (void)promptBulkImportFacultyModal {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    [panel setCanChooseFiles:YES];
    [panel setCanChooseDirectories:NO];
    [panel setAllowsMultipleSelection:NO];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [panel setAllowedFileTypes:@[@"csv", @"txt"]];
#pragma clang diagnostic pop
    if ([panel runModal] == NSModalResponseOK) {
        NSURL *url = [[panel URLs] firstObject];
        NSError *readErr = nil;
        NSString *csvData = [NSString stringWithContentsOfURL:url encoding:NSUTF8StringEncoding error:&readErr];
        if (csvData) {
            [[MacKmsApiClient sharedClient] importUsersCsv:csvData completion:^(BOOL success, NSDictionary * _Nullable summary, NSString * _Nullable errorMessage) {
                if (success && summary) {
                    NSAlert *alert = [[NSAlert alloc] init];
                    [alert setMessageText:@"Bulk Import Complete"];
                    [alert setInformativeText:[NSString stringWithFormat:@"Processed %d rows.\nImported: %d\nFailed: %d",
                                               [summary[@"totalRows"] intValue], [summary[@"importedCount"] intValue], [summary[@"failedCount"] intValue]]];
                    [alert runModal];
                    [self refreshData];
                } else {
                    NSAlert *alert = [[NSAlert alloc] init];
                    [alert setMessageText:@"Import Failed"];
                    [alert setInformativeText:errorMessage ? errorMessage : @"API error processing CSV import."];
                    [alert runModal];
                }
            }];
        }
    }
}

- (void)promptBulkImportStudentModal {
    [self promptBulkImportFacultyModal]; // Shared CSV import endpoint
}

- (void)promptCreateClassModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Create New Laboratory Class"];
    [alert setInformativeText:@"Enter module and schedule details:"];
    [alert addButtonWithTitle:@"Create Class"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 160)];
    NSTextField *code = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 125, 320, 24)];
    [code setPlaceholderString:@"Course Code"];
    NSTextField *name = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 95, 320, 24)];
    [name setPlaceholderString:@"Course / Module Name"];
    NSTextField *sec = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 65, 320, 24)];
    [sec setPlaceholderString:@"Section (e.g. Section A)"];
    NSTextField *tim = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 35, 320, 24)];
    [tim setPlaceholderString:@"Timing"];
    NSTextField *rm = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 5, 320, 24)];
    [rm setPlaceholderString:@"Lab Room"];

    [acc addSubview:code];
    [acc addSubview:name];
    [acc addSubview:sec];
    [acc addSubview:tim];
    [acc addSubview:rm];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *sCode = [code stringValue];
        NSString *sName = [name stringValue];
        NSString *sSec = [sec stringValue];
        NSString *sTim = [tim stringValue];
        NSString *sRm = [rm stringValue];

        if (sCode.length > 0 && sName.length > 0) {
            NSDictionary *classDict = @{
                @"courseCode": sCode,
                @"courseName": sName,
                @"section": (sSec.length > 0 ? sSec : @"Section A"),
                @"timing": (sTim.length > 0 ? sTim : @""),
                @"labRoom": (sRm.length > 0 ? sRm : @"")
            };

            [[MacKmsApiClient sharedClient] createClass:classDict completion:^(BOOL success, NSDictionary * _Nullable createdClass, NSString * _Nullable errorMessage) {
                (void)createdClass;
                if (success) {
                    [self refreshData];
                } else {
                    NSAlert *err = [[NSAlert alloc] init];
                    [err setMessageText:@"Failed to Create Class"];
                    [err setInformativeText:errorMessage ? errorMessage : @"API error creating class."];
                    [err runModal];
                }
            }];
        }
    }
}

- (void)promptChangePasswordModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Change Account Password"];
    [alert setInformativeText:@"Enter your current and new password:"];
    [alert addButtonWithTitle:@"Update Password"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 80)];
    NSSecureTextField *oldPwd = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 45, 320, 24)];
    [oldPwd setPlaceholderString:@"Current Password"];
    NSSecureTextField *newPwd = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 10, 320, 24)];
    [newPwd setPlaceholderString:@"New Password (min 6 characters)"];

    [acc addSubview:oldPwd];
    [acc addSubview:newPwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *sOld = [oldPwd stringValue];
        NSString *sNew = [newPwd stringValue];
        if (sNew.length < 6) {
            NSAlert *err = [[NSAlert alloc] init];
            [err setMessageText:@"Password Too Short"];
            [err setInformativeText:@"Password must be at least 6 characters long."];
            [err runModal];
            return;
        }

        [[MacKmsApiClient sharedClient] changePasswordOld:sOld new:sNew completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                NSAlert *ok = [[NSAlert alloc] init];
                [ok setMessageText:@"Password Changed"];
                [ok setInformativeText:@"Your account password has been successfully updated."];
                [ok runModal];
            } else {
                NSAlert *err = [[NSAlert alloc] init];
                [err setMessageText:@"Failed to Change Password"];
                [err setInformativeText:errorMessage ? errorMessage : @"Current password incorrect."];
                [err runModal];
            }
        }];
    }
}

- (void)promptVeyonLockAll {
    [[MacKmsApiClient sharedClient] remoteLockAll:^(BOOL success, NSString * _Nullable errorMessage) {
        if (success) {
            [self refreshData];
            NSAlert *al = [[NSAlert alloc] init];
            [al setMessageText:@"All Workstations Locked"];
            [al setInformativeText:@"Lock command applied to all workstations."];
            [al runModal];
        } else {
            NSAlert *al = [[NSAlert alloc] init];
            [al setMessageText:@"Command Failed"];
            [al setInformativeText:errorMessage ? errorMessage : @"Could not lock workstations."];
            [al runModal];
        }
    }];
}

- (void)promptVeyonUnlockAll {
    [[MacKmsApiClient sharedClient] remoteUnlockAll:^(BOOL success, NSString * _Nullable errorMessage) {
        if (success) {
            [self refreshData];
            NSAlert *al = [[NSAlert alloc] init];
            [al setMessageText:@"All Workstations Unlocked"];
            [al setInformativeText:@"Unlock command applied to all workstations."];
            [al runModal];
        } else {
            NSAlert *al = [[NSAlert alloc] init];
            [al setMessageText:@"Command Failed"];
            [al setInformativeText:errorMessage ? errorMessage : @"Could not unlock workstations."];
            [al runModal];
        }
    }];
}

- (void)promptBroadcastModal {
    // Phase 2 (KMS-D-009): previously a false "broadcast active" alert that
    // sent nothing. Now collects title+content and POSTs /api/v1/remote/broadcast.
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Faculty Broadcast to All Lab Workstations"];
    [alert setInformativeText:@"Enter the notice shown on every student workstation:"];
    [alert addButtonWithTitle:@"Broadcast Now"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *box = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 84)];
    NSTextField *titleField = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 54, 320, 24)];
    [titleField setPlaceholderString:@"e.g. Exam Instruction"];
    NSTextField *contentField = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 320, 48)];
    [contentField setPlaceholderString:@"Notice content..."];
    [box addSubview:titleField];
    [box addSubview:contentField];
    [alert setAccessoryView:box];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *sTitle = [titleField stringValue];
        NSString *sContent = [contentField stringValue];
        if (sTitle.length == 0 || sContent.length == 0) {
            NSAlert *warn = [[NSAlert alloc] init];
            [warn setMessageText:@"Input Required"];
            [warn setInformativeText:@"Please enter both a title and notice content."];
            [warn runModal];
            return;
        }
        [[MacKmsApiClient sharedClient] remoteBroadcastWithTitle:sTitle content:sContent completion:^(BOOL success, NSString * _Nullable errorMessage) {
            NSAlert *done = [[NSAlert alloc] init];
            if (success) {
                [done setMessageText:@"Broadcast Queued"];
                [done setInformativeText:@"Agents display the notice on next heartbeat."];
            } else {
                [done setMessageText:@"Broadcast Failed"];
                [done setInformativeText:errorMessage ? errorMessage : @"Failed to queue broadcast."];
            }
            [done runModal];
        }];
    }
}

- (void)promptVeyonEnforceRules {
    NSDictionary *rules = @{
        @"blockAppSwitching": @YES,
        @"blockClipboard": @YES
    };
    [[MacKmsApiClient sharedClient] remoteEnforceRules:rules completion:^(BOOL success, NSString * _Nullable errorMessage) {
        if (success) {
            NSAlert *al = [[NSAlert alloc] init];
            [al setMessageText:@"Security Policies Enforced"];
            // Phase 2 (KMS-D-016): report only what the server applies —
            // app-switch and clipboard restrictions on the active session.
            [al setInformativeText:@"Application-switch lockdown and clipboard isolation applied to the active exam session policy."];
            [al runModal];
        } else {
            NSAlert *al = [[NSAlert alloc] init];
            [al setMessageText:@"Rule Enforcement Failed"];
            [al setInformativeText:errorMessage ? errorMessage : @"API error enforcing rules."];
            [al runModal];
        }
    }];
}

- (void)promptVeyonSendMessage:(int)stationIdx {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Send Announcement"];
    [alert setInformativeText:(stationIdx < 0) ? @"Enter announcement to broadcast to all lab workstations:" : @"Enter message for this workstation:"];
    [alert addButtonWithTitle:@"Send Announcement"];
    [alert addButtonWithTitle:@"Cancel"];

    NSTextField *msgField = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 320, 24)];
    [msgField setPlaceholderString:@"e.g. Please open Chapter 4 lab exercise on terminal."];
    [alert setAccessoryView:msgField];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *sMsg = [msgField stringValue];
        if (sMsg.length > 0) {
            NSString *target = (stationIdx < 0) ? @"All Connected Workstations" : [NSString stringWithUTF8String:m_stations[stationIdx].hostname.c_str()];
            [[MacKmsApiClient sharedClient] remoteSendMessage:sMsg target:target completion:^(BOOL success, NSString * _Nullable errorMessage) {
                if (success) {
                    NSAlert *sent = [[NSAlert alloc] init];
                    [sent setMessageText:@"Announcement Dispatched"];
                    [sent setInformativeText:@"Message queued for delivery."];
                    [sent runModal];
                } else {
                    NSAlert *sent = [[NSAlert alloc] init];
                    [sent setMessageText:@"Dispatch Failed"];
                    [sent setInformativeText:errorMessage ? errorMessage : @"Failed to send message."];
                    [sent runModal];
                }
            }];
        }
    }
}

- (void)promptVeyonOpenUrl:(int)stationIdx {
    (void)stationIdx;
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Push URL to Workstations"];
    [alert setInformativeText:@"Enter URL to open on student browsers:"];
    [alert addButtonWithTitle:@"Open URL"];
    [alert addButtonWithTitle:@"Cancel"];

    NSTextField *urlField = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 320, 24)];
    [urlField setPlaceholderString:@"https://karunya.edu/labs"];
    [alert setAccessoryView:urlField];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSString *sUrl = [urlField stringValue];
        if (sUrl.length > 0) {
            [[MacKmsApiClient sharedClient] remoteOpenUrl:sUrl target:@"All Lab Workstations" completion:^(BOOL success, NSString * _Nullable errorMessage) {
                if (success) {
                    NSAlert *sent = [[NSAlert alloc] init];
                    [sent setMessageText:@"Remote URL Dispatched"];
                    [sent setInformativeText:@"URL dispatch signal queued for student workstations."];
                    [sent runModal];
                } else {
                    NSAlert *sent = [[NSAlert alloc] init];
                    [sent setMessageText:@"Dispatch Failed"];
                    [sent setInformativeText:errorMessage ? errorMessage : @"Failed to open URL."];
                    [sent runModal];
                }
            }];
        }
    }
}

- (void)promptVeyonPowerAction:(int)stationIdx {
    (void)stationIdx;
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Reboot Lab Workstations"];
    [alert setInformativeText:@"Are you sure you want to reboot student workstations? Active unsaved work will be lost."];
    [alert addButtonWithTitle:@"Reboot"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleWarning];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        [[MacKmsApiClient sharedClient] remotePowerAction:@"reboot" target:@"All Lab Workstations" completion:^(BOOL success, NSString * _Nullable errorMessage) {
            if (success) {
                NSAlert *sent = [[NSAlert alloc] init];
                [sent setMessageText:@"Power Action Dispatched"];
                [sent setInformativeText:@"Reboot signal queued for student agents."];
                [sent runModal];
            } else {
                NSAlert *sent = [[NSAlert alloc] init];
                [sent setMessageText:@"Action Failed"];
                [sent setInformativeText:errorMessage ? errorMessage : @"Failed to dispatch reboot."];
                [sent runModal];
            }
        }];
    }
}

- (void)promptConfigureSectionTimingModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Configure Lab Section & Timing"];
    [alert setInformativeText:@"Update the active lab schedule:"];
    [alert addButtonWithTitle:@"Save Timing"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 95)];
    NSTextField *sec = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 65, 320, 24)];
    [sec setStringValue:[NSString stringWithUTF8String:m_activeSection.c_str()]];
    NSTextField *tim = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 35, 320, 24)];
    [tim setStringValue:[NSString stringWithUTF8String:m_activeTiming.c_str()]];
    NSTextField *rm = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 5, 320, 24)];
    [rm setStringValue:[NSString stringWithUTF8String:m_activeRoom.c_str()]];

    [acc addSubview:sec];
    [acc addSubview:tim];
    [acc addSubview:rm];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        m_activeSection = [[sec stringValue] UTF8String];
        m_activeTiming = [[tim stringValue] UTF8String];
        m_activeRoom = [[rm stringValue] UTF8String];

        NSDictionary *dict = @{
            @"classId": [NSString stringWithUTF8String:m_activeCourseCode.c_str()],
            @"section": [sec stringValue],
            @"scheduleTiming": [tim stringValue],
            @"labRoom": [rm stringValue]
        };

        [[MacKmsApiClient sharedClient] configureActiveTiming:dict completion:^(BOOL success, NSString * _Nullable errorMessage) {
            (void)success; (void)errorMessage;
            [self refreshData];
        }];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptStartSession {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Launch Live Lab Session"];
    if (m_activeCourseCode.empty() || m_activeCourseCode == "No active laboratory session.") {
        [alert setInformativeText:@"No laboratory class selected. Please create a class first."];
        [alert runModal];
        return;
    }

    NSString *info = [NSString stringWithFormat:@"Active monitoring session launched for %s (%s).",
                      m_activeCourseCode.c_str(), m_activeSection.c_str()];
    [alert setInformativeText:info];
    [alert runModal];

    NSDictionary *policy = @{
        @"screenMonitoring": @YES,
        @"blockAppSwitching": @YES,
        @"blockClipboard": @YES
    };
    [[MacKmsApiClient sharedClient] startSessionWithClassId:[NSString stringWithUTF8String:m_activeCourseCode.c_str()]
                                                      title:[NSString stringWithFormat:@"%s Lab", m_activeCourseCode.c_str()]
                                                     policy:policy
                                                 completion:^(BOOL success, NSDictionary * _Nullable sessionInfo, NSString * _Nullable errorMessage) {
        (void)success; (void)sessionInfo; (void)errorMessage;
        [self refreshData];
    }];
}

@end

// -------------------------------------------------------------------------------------------------
// Application Delegate & Native Window Setup
// -------------------------------------------------------------------------------------------------
@interface KMSAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property (strong) NSWindow *window;
@property (strong) KMSDesktopView *desktopView;
@property (copy) NSString *host;
@property (assign) uint16_t port;
- (instancetype)initWithHost:(NSString *)host port:(uint16_t)port;
- (instancetype)initWithPort:(uint16_t)p;
@end

@implementation KMSAppDelegate

- (instancetype)initWithHost:(NSString *)host port:(uint16_t)port {
    self = [super init];
    if (self) {
        _host = (host && host.length > 0) ? [host copy] : @"127.0.0.1";
        _port = port > 0 ? port : 8080;
    }
    return self;
}

- (instancetype)initWithPort:(uint16_t)p {
    return [self initWithHost:@"127.0.0.1" port:(p > 0 ? p : 8080)];
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    NSRect frame = NSMakeRect(100, 100, 1360, 860);
    NSUInteger styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;

    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:styleMask
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    [self.window setTitle:@"Karunya Monitoring System (KMS) — Enterprise Native Platform"];
    [self.window setMinSize:NSMakeSize(1024, 700)];
    [self.window center];
    [self.window setDelegate:self];

    self.desktopView = [[KMSDesktopView alloc] initWithFrame:[[self.window contentView] bounds] host:self.host port:self.port];
    [self.desktopView setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
    [[self.window contentView] addSubview:self.desktopView];

    [self.window setReleasedWhenClosed:NO];
    [self.window setIsVisible:YES];
    [self.window makeKeyAndOrderFront:nil];
    [self.window orderFrontRegardless];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    [NSApp stop:nil];
}

@end

static void setupApplicationMenu() {
    NSMenu *mainMenu = [[NSMenu alloc] init];

    // KMS Menu
    NSMenuItem *appMenuItem = [[NSMenuItem alloc] init];
    [mainMenu addItem:appMenuItem];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [appMenu addItemWithTitle:@"About KMS" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Hide KMS" action:@selector(hide:) keyEquivalent:@"h"];
    [appMenu addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
    [[appMenu itemAtIndex:[appMenu numberOfItems] - 1] setKeyEquivalentModifierMask:NSEventModifierFlagOption | NSEventModifierFlagCommand];
    [appMenu addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Quit KMS" action:@selector(terminate:) keyEquivalent:@"q"];
    [appMenuItem setSubmenu:appMenu];

    // Edit Menu
    NSMenuItem *editMenuItem = [[NSMenuItem alloc] init];
    [mainMenu addItem:editMenuItem];
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [editMenu addItemWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"Z"];
    [editMenu addItem:[NSMenuItem separatorItem]];
    [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [editMenuItem setSubmenu:editMenu];

    // Window Menu
    NSMenuItem *windowMenuItem = [[NSMenuItem alloc] init];
    [mainMenu addItem:windowMenuItem];
    NSMenu *windowMenu = [[NSMenu alloc] initWithTitle:@"Window"];
    [windowMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [windowMenu addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [windowMenu addItem:[NSMenuItem separatorItem]];
    [windowMenu addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    [windowMenuItem setSubmenu:windowMenu];

    [NSApp setMainMenu:mainMenu];
}

namespace kms::console::gui {

int NativeDesktopApp::run(uint16_t httpPort) {
    std::string host = "";
    @try {
        std::string cfg = kms::console::api::KmsApiClient::instance().getServerHost();
        if (!cfg.empty()) host = cfg;
        else if (const char* envH = std::getenv("KMS_SERVER_HOST")) host = envH;
    } @catch (...) {
    }
    return runMacOS(host, httpPort);
}

int NativeDesktopApp::runMacOS(const std::string &host, uint16_t httpPort) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];

        setupApplicationMenu();

        NSString *nsHost = host.empty() ? @""
                                        : [NSString stringWithUTF8String:host.c_str()];
        uint16_t port = httpPort > 0 ? httpPort : 8080;
        @try {
            uint16_t cfgPort = kms::console::api::KmsApiClient::instance().getServerPort();
            if (httpPort == 0 && cfgPort > 0) port = cfgPort;
        } @catch (...) {
        }
        KMSAppDelegate *delegate = [[KMSAppDelegate alloc] initWithHost:nsHost port:port];
        [app setDelegate:delegate];
        [app finishLaunching];
        if (!delegate.window) {
            NSNotification *launchNotif = [NSNotification notificationWithName:NSApplicationDidFinishLaunchingNotification object:app];
            [delegate applicationDidFinishLaunching:launchNotif];
        }
        [app activateIgnoringOtherApps:YES];
        [app run];
    }
    return 0;
}

// Back-compat wrapper: seed host from KmsApiClient singleton.
int NativeDesktopApp::runMacOS(uint16_t httpPort) {
    std::string host = "";
    @try {
        std::string cfg = kms::console::api::KmsApiClient::instance().getServerHost();
        if (!cfg.empty()) host = cfg;
        else if (const char* envH = std::getenv("KMS_SERVER_HOST")) host = envH;
    } @catch (...) {
    }
    return runMacOS(host, httpPort);
}

} // namespace kms::console::gui

#else

namespace kms::console::gui {

int NativeDesktopApp::run(uint16_t /*httpPort*/) {
    return 0;
}

} // namespace kms::console::gui

#endif
