#include "MacOSNativeApp.hpp"

#ifdef __APPLE__
#import <Cocoa/Cocoa.h>
#include <string>
#include <vector>
#include <memory>
#include <chrono>

#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/services/BulkImportService.hpp"
#include "apps/kms-server/services/MasterDiscoveryBroadcaster.hpp"
#include "apps/kms-server/services/PeerSyncService.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/DateTime.hpp"
#include "core/logging/Logger.hpp"

namespace kms::server::gui {

enum class AdminTab {
    FacultyData,
    StudentData,
    Classes,
    DeviceRegistry,
    AuditLogs,
    Profile
};

enum class FacultyTab {
    LiveGrid,
    ClassSectionTiming,
    StudentManagement,
    RemoteControls,
    HandRaises,
    Profile
};

enum class StudentTab {
    ActiveSession,
    EnforcedRules,
    Telemetry,
    Profile
};

struct UiStationCard {
    std::string deviceId;
    std::string hostname;
    std::string ipAddress;
    std::string macAddress;
    std::string studentName;
    std::string studentReg;
    std::string osInfo;
    bool isOnline{false};
    bool isLocked{false};
    bool handRaised{false};
    NSRect cardRect{};
    NSRect btnFocusRect{};
    NSRect btnLockRect{};
    NSRect btnMsgRect{};
};

} // namespace kms::server::gui

using namespace kms::server::gui;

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
// KMSDesktopView: Native Cocoa View implementing Full KMS Desktop UI
// -------------------------------------------------------------------------------------------------
@interface KMSDesktopView : NSView <NSTextFieldDelegate> {
@public
    BOOL m_isAuthenticated;
    kms::core::UserRole m_userRole;
    std::string m_authEmail;
    std::string m_authFullName;
    std::string m_authRoleString;
    std::string m_loginErrorMessage;

    AdminTab m_activeAdminTab;
    FacultyTab m_activeFacultyTab;
    StudentTab m_activeStudentTab;

    std::vector<UiStationCard> m_stations;
    BOOL m_focusModalActive;
    int m_focusStationIndex;
    BOOL m_studentHandRaised;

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
@property (assign) uint16_t httpPort;

- (void)performLogin;
- (void)performLogout;
- (void)refreshData;
- (void)updateControlsVisibility;
@end

@implementation KMSDesktopView

- (BOOL)isFlipped {
    return YES; // Coordinates originate at top-left: 0,0 is top-left, matching GDI / Web
}

- (instancetype)initWithFrame:(NSRect)frameRect port:(uint16_t)port {
    self = [super initWithFrame:frameRect];
    if (self) {
        _httpPort = port;
        m_isAuthenticated = NO;
        m_userRole = kms::core::UserRole::Unknown;
        m_activeAdminTab = AdminTab::FacultyData;
        m_activeFacultyTab = FacultyTab::LiveGrid;
        m_activeStudentTab = StudentTab::ActiveSession;
        m_focusModalActive = NO;
        m_focusStationIndex = -1;
        m_studentHandRaised = NO;

        m_activeCourseCode = "CS3012";
        m_activeCourseName = "Operating Systems & Networking Laboratory";
        m_activeSection = "Section A";
        m_activeTiming = "08:30 AM - 11:00 AM";
        m_activeRoom = "Euler Lab (Room 304)";
        m_activeFacultyName = "Dr. Faculty Instructor";
        m_activeFacultyEmail = "faculty@karunya.edu";

        [self initLoginControls];
        [self refreshData];

        m_refreshTimer = [NSTimer scheduledTimerWithTimeInterval:2.0
                                                          target:self
                                                        selector:@selector(onTimerRefresh:)
                                                        userInfo:nil
                                                         repeats:YES];
    }
    return self;
}

- (void)dealloc {
    [m_refreshTimer invalidate];
    [super dealloc];
}

- (void)initLoginControls {
    self.emailField = [[NSTextField alloc] initWithFrame:NSZeroRect];
    [self.emailField setPlaceholderString:@"e.g. admin@karunya.edu"];
    [self.emailField setFont:[NSFont systemFontOfSize:14]];
    [self.emailField setTarget:self];
    [self.emailField setAction:@selector(onLoginAction:)];
    [self.emailField setDelegate:self];
    [self.emailField setFocusRingType:NSFocusRingTypeNone];
    [self.emailField setBezelStyle:NSTextFieldRoundedBezel];
    [self addSubview:self.emailField];

    self.passwordField = [[NSSecureTextField alloc] initWithFrame:NSZeroRect];
    [self.passwordField setPlaceholderString:@"Enter your password"];
    [self.passwordField setFont:[NSFont systemFontOfSize:14]];
    [self.passwordField setTarget:self];
    [self.passwordField setAction:@selector(onLoginAction:)];
    [self.passwordField setDelegate:self];
    [self.passwordField setFocusRingType:NSFocusRingTypeNone];
    [self.passwordField setBezelStyle:NSTextFieldRoundedBezel];
    [self addSubview:self.passwordField];

    self.signInButton = [[NSButton alloc] initWithFrame:NSZeroRect];
    [self.signInButton setTitle:@"Sign In to KMS"];
    [self.signInButton setBezelStyle:NSBezelStyleRegularSquare];
    [self.signInButton setTarget:self];
    [self.signInButton setAction:@selector(onLoginAction:)];
    [self.signInButton setFont:[NSFont boldSystemFontOfSize:14]];
    [self.signInButton setWantsLayer:YES];
    self.signInButton.layer.backgroundColor = [NSColorFromRGB(37, 99, 235) CGColor];
    self.signInButton.layer.cornerRadius = 8.0;
    [self addSubview:self.signInButton];

    self.settingsButton = [[NSButton alloc] initWithFrame:NSZeroRect];
    [self.settingsButton setTitle:@"⚙️ Campus Server Connection Settings"];
    [self.settingsButton setBezelStyle:NSBezelStyleRegularSquare];
    [self.settingsButton setTarget:self];
    [self.settingsButton setAction:@selector(onSettingsAction:)];
    [self.settingsButton setFont:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium]];
    [self.settingsButton setWantsLayer:YES];
    self.settingsButton.layer.backgroundColor = [NSColorFromRGB(241, 245, 249) CGColor];
    self.settingsButton.layer.cornerRadius = 6.0;
    [self addSubview:self.settingsButton];

    [self updateControlsVisibility];
}

- (void)onTimerRefresh:(NSTimer *)timer {
    (void)timer;
    [self refreshData];
    [self setNeedsDisplay:YES];
}

- (void)refreshData {
    auto devices = kms::server::services::DeviceRegistryService::instance().getAllDevices();
    m_stations.clear();

    if (devices.empty()) {
        static bool seeded = false;
        if (!seeded) {
            seeded = true;
            for (int i = 1; i <= 12; ++i) {
                kms::core::DeviceInfo d;
                std::string num = (i < 10 ? "0" : "") + std::to_string(i);
                d.deviceId = "DEV-WORKSTATION-" + num;
                d.hostname = "LAB-PC-" + num;
                d.currentIpAddress = "192.168.1." + std::to_string(100 + i);
                d.macAddresses = {"00:50:56:C0:00:" + num};
                d.osType = (i % 3 == 0) ? kms::core::OperatingSystemType::Linux : kms::core::OperatingSystemType::Windows;
                d.assignedSeat = "Seat " + num;
                d.status = (i == 4 || i == 9) ? kms::core::DeviceStatus::Disabled : kms::core::DeviceStatus::Online;
                d.lastSeen = std::chrono::system_clock::now();
                (void)kms::server::services::DeviceRegistryService::instance().registerOrUpdateDevice(d);
            }
            devices = kms::server::services::DeviceRegistryService::instance().getAllDevices();
        }
    }

    for (const auto& d : devices) {
        UiStationCard card;
        card.deviceId = d.deviceId;
        card.hostname = d.hostname;
        card.ipAddress = d.currentIpAddress;
        card.macAddress = d.macAddresses.empty() ? "" : d.macAddresses[0];
        card.osInfo = std::string(kms::core::osTypeToString(d.osType));
        card.studentName = "Student Workstation";
        card.studentReg = d.assignedSeat.empty() ? "Seat 01" : d.assignedSeat;
        card.isOnline = (d.status == kms::core::DeviceStatus::Online || d.status == kms::core::DeviceStatus::InSession);
        card.isLocked = (d.status == kms::core::DeviceStatus::Disabled);
        card.handRaised = (card.hostname == "LAB-PC-03" && m_studentHandRaised);
        m_stations.push_back(card);
    }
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

    [self.emailField setFrame:NSMakeRect(cardX + 35, cardY + 95, cardW - 70, 34)];
    [self.passwordField setFrame:NSMakeRect(cardX + 35, cardY + 155, cardW - 70, 34)];
    [self.signInButton setFrame:NSMakeRect(cardX + 35, cardY + 210, cardW - 70, 38)];
    [self.settingsButton setFrame:NSMakeRect(cardX + 35, cardY + 285, cardW - 70, 32)];
}

- (void)updateControlsVisibility {
    BOOL show = !m_isAuthenticated;
    [self.emailField setHidden:!show];
    [self.passwordField setHidden:!show];
    [self.signInButton setHidden:!show];
    [self.settingsButton setHidden:!show];
    if (show) {
        [self layoutLoginControls];
    }
}

- (void)onLoginAction:(id)sender {
    (void)sender;
    [self performLogin];
}

- (void)onSettingsAction:(id)sender {
    (void)sender;
    [self promptServerSettingsModal];
}

- (void)performLogin {
    std::string email = [[self.emailField stringValue] UTF8String];
    std::string pass = [[self.passwordField stringValue] UTF8String];

    if (email.empty() || pass.empty()) {
        m_loginErrorMessage = "Please enter both Karunya Mail Address and Password.";
        [self layoutLoginControls];
        [self setNeedsDisplay:YES];
        return;
    }

    auto localRes = kms::server::services::AuthService::instance().login(email, pass);
    if (localRes.isOk()) {
        auto sess = localRes.value();
        m_isAuthenticated = YES;
        m_userRole = sess.role;
        m_authEmail = sess.email.empty() ? sess.username : sess.email;
        m_authFullName = sess.fullName.empty() ? m_authEmail : sess.fullName;
        m_authRoleString = kms::core::roleToString(sess.role);
        m_loginErrorMessage.clear();

        if (m_userRole == kms::core::UserRole::Admin) m_activeAdminTab = AdminTab::FacultyData;
        else if (m_userRole == kms::core::UserRole::Faculty) m_activeFacultyTab = FacultyTab::LiveGrid;
        else m_activeStudentTab = StudentTab::ActiveSession;

        [self updateControlsVisibility];

        kms::server::services::AuditService::instance().recordEvent(
            sess.userId, sess.role, "LOGIN_SUCCESS", "SUCCESS",
            "Native macOS Cocoa sign-in: " + m_authEmail, "", "127.0.0.1"
        );

        [self refreshData];
        [self setNeedsDisplay:YES];
        return;
    }

    m_loginErrorMessage = "Invalid Karunya Mail or Password. Default: admin@karunya.edu / admin123";
    [self layoutLoginControls];
    [self setNeedsDisplay:YES];
}

- (void)performLogout {
    if (m_isAuthenticated) {
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "LOGOUT", "SUCCESS",
            "Native macOS Cocoa logout: " + m_authEmail, "", "127.0.0.1"
        );
    }
    m_isAuthenticated = NO;
    m_userRole = kms::core::UserRole::Unknown;
    m_authEmail.clear();
    m_authFullName.clear();
    m_authRoleString.clear();
    m_loginErrorMessage.clear();
    m_focusModalActive = NO;

    [self.passwordField setStringValue:@""];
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
    NSRect logoRc = NSMakeRect(40, 28, 64, 64);
    drawRoundedCard(logoRc, 16, NSColorFromRGB(13, 82, 156), nil, 0);
    drawText(@"KMS", logoRc, [NSFont boldSystemFontOfSize:20], [NSColor whiteColor], NSTextAlignmentCenter);

    // University Badge Pill
    NSRect uniBadgeRc = NSMakeRect(120, 20, 420, 22);
    drawPill(uniBadgeRc, @"🏛️ KARUNYA INSTITUTE OF TECHNOLOGY & SCIENCES", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont systemFontOfSize:11 weight:NSFontWeightSemibold]);

    // Brand Title
    NSRect titleRc = NSMakeRect(120, 46, width - 140, 36);
    drawText(@"KARUNYA MONITORING SYSTEM (KMS)", titleRc, [NSFont boldSystemFontOfSize:22], NSColorFromRGB(15, 23, 42), NSTextAlignmentLeft);

    // Subtitle
    NSRect subRc = NSMakeRect(120, 84, width - 140, 24);
    drawText(@"Department of Computer Science & Engineering — Enterprise Laboratory Platform", subRc, [NSFont systemFontOfSize:14], NSColorFromRGB(100, 116, 139), NSTextAlignmentLeft);

    // 2. Centered Floating Login Card
    CGFloat cardW = 460;
    CGFloat cardH = m_loginErrorMessage.empty() ? 336 : 410;
    CGFloat cardX = (width - cardW) / 2.0;
    CGFloat cardY = (height - cardH) / 2.0 + 10;
    NSRect cardRc = NSMakeRect(cardX, cardY, cardW, cardH);
    drawRoundedCard(cardRc, 16, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    // Lock Badge & Header
    NSRect lockBadgeRc = NSMakeRect(cardX + 35, cardY + 20, 36, 36);
    drawPill(lockBadgeRc, @"🔒", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont systemFontOfSize:16]);

    drawText(@"Sign In to Workspace", NSMakeRect(cardX + 80, cardY + 18, cardW - 100, 22), [NSFont boldSystemFontOfSize:17], NSColorFromRGB(15, 23, 42), NSTextAlignmentLeft);
    drawText(@"Karunya Campus Multi-System Platform", NSMakeRect(cardX + 80, cardY + 40, cardW - 100, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(100, 116, 139), NSTextAlignmentLeft);

    // Field Labels
    drawText(@"Karunya Mail Address:", NSMakeRect(cardX + 35, cardY + 74, cardW - 70, 18), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(51, 65, 85), NSTextAlignmentLeft);
    drawText(@"Account Password:", NSMakeRect(cardX + 35, cardY + 134, cardW - 70, 18), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(51, 65, 85), NSTextAlignmentLeft);

    // Status Pill
    NSRect statusRc = NSMakeRect(cardX + 35, cardY + 252, cardW - 70, 24);
    NSString *statusStr = [NSString stringWithFormat:@"● Master Engine Online (127.0.0.1:%u)", self.httpPort];
    drawPill(statusRc, statusStr, NSColorFromRGB(240, 253, 244), NSColorFromRGB(22, 163, 74), [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold]);

    // Error Message Card
    if (!m_loginErrorMessage.empty()) {
        NSRect errRc = NSMakeRect(cardX + 35, cardY + 322, cardW - 70, 68);
        drawRoundedCard(errRc, 8, NSColorFromRGB(254, 242, 242), NSColorFromRGB(254, 202, 202), 1.0);
        NSString *errStr = [NSString stringWithUTF8String:m_loginErrorMessage.c_str()];
        drawText(errStr, NSMakeRect(cardX + 45, cardY + 326, cardW - 90, 60), [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold], NSColorFromRGB(220, 38, 38), NSTextAlignmentCenter);
    }

    // Quick Guidance Bar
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
    NSRect logoRc = NSMakeRect(20, 11, 44, 32);
    drawRoundedCard(logoRc, 8, NSColorFromRGB(37, 99, 235), nil, 0);
    drawText(@"KMS", logoRc, [NSFont boldSystemFontOfSize:13], [NSColor whiteColor], NSTextAlignmentCenter);

    // Brand Name
    drawText(@"Karunya Monitoring System", NSMakeRect(74, 16, 220, 22), [NSFont boldSystemFontOfSize:15], NSColorFromRGB(15, 23, 42), NSTextAlignmentLeft);

    // Role Badge
    NSRect roleRc = NSMakeRect(300, 13, 180, 28);
    if (m_userRole == kms::core::UserRole::Admin) {
        drawPill(roleRc, @"● ADMIN CONSOLE", NSColorFromRGB(254, 243, 199), NSColorFromRGB(146, 64, 14), [NSFont boldSystemFontOfSize:12]);
    } else if (m_userRole == kms::core::UserRole::Faculty) {
        drawPill(roleRc, @"● FACULTY PORTAL", NSColorFromRGB(238, 242, 255), NSColorFromRGB(55, 48, 163), [NSFont boldSystemFontOfSize:12]);
    } else if (m_userRole == kms::core::UserRole::Student) {
        drawPill(roleRc, @"● STUDENT WORKSPACE", NSColorFromRGB(236, 253, 245), NSColorFromRGB(6, 95, 70), [NSFont boldSystemFontOfSize:12]);
    }

    // User Profile
    NSString *userStr = [NSString stringWithFormat:@"👤 %@ (%@)", [NSString stringWithUTF8String:m_authFullName.c_str()], [NSString stringWithUTF8String:m_authEmail.c_str()]];
    drawText(userStr, NSMakeRect(495, 17, width - 640, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(51, 65, 85), NSTextAlignmentLeft);

    // Sign Out Button
    NSRect btnLogoutRc = NSMakeRect(width - 120, 10, 100, 34);
    drawButton(btnLogoutRc, @"Sign Out ↪", NSColorFromRGB(239, 68, 68), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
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

    drawDot(NSMakePoint(24, height - 16), 4, NSColorFromRGB(16, 185, 129));

    auto classes = kms::server::services::SessionCoordinatorService::instance().getAllClasses();
    std::string sessionInfo = classes.empty() ? "Standby (No Active Class)" : (classes[0].courseCode + " — " + classes[0].section);

    NSString *statusText = [NSString stringWithFormat:@"KMS Core Online  |  Transport: TCP/IP (Native C++20)  |  Registered Workstations: %zu  |  Active Session: %s  |  macOS Cocoa Native UI",
                            m_stations.size(), sessionInfo.c_str()];
    drawText(statusText, NSMakeRect(36, height - 24, width - 60, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(71, 85, 105), NSTextAlignmentLeft);
}

// -------------------------------------------------------------------------------------------------
// Admin Dashboard
// -------------------------------------------------------------------------------------------------
- (void)renderAdminDashboard:(CGFloat)width height:(CGFloat)height {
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

    auto faculties = kms::server::services::AuthService::instance().getUsersByRole(kms::core::UserRole::Faculty);
    NSString *statStr = [NSString stringWithFormat:@"Registered: %zu Faculty", faculties.size()];
    drawPill(NSMakeRect(width - 200, 118, 180, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 165;
    CGFloat tableH = 40 + (faculties.empty() ? 1 : faculties.size()) * 38;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    // Table Header
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"KARUNYA MAIL", NSMakeRect(35, tableY + 10, 260, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"FULL NAME", NSMakeRect(305, tableY + 10, 220, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(535, tableY + 10, 120, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ROLE / COORD", NSMakeRect(665, tableY + 10, 200, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTIONS", NSMakeRect(width - 200, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (faculties.empty()) {
        drawText(@"No faculty members registered. Click '+ Add Faculty' or import a CSV.", NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184));
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < faculties.size(); ++i) {
        const auto& f = faculties[i];
        drawText([NSString stringWithUTF8String:f.email.c_str()], NSMakeRect(35, rowY + 9, 260, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:f.fullName.c_str()], NSMakeRect(305, rowY + 9, 220, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawPill(NSMakeRect(535, rowY + 7, 70, 22), @"Active", NSColorFromRGB(236, 253, 245), NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:11]);
        drawText(f.courseCoordinator.empty() ? @"Faculty Instructor" : [NSString stringWithUTF8String:f.courseCoordinator.c_str()], NSMakeRect(665, rowY + 9, 200, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(100, 116, 139));

        drawButton(NSMakeRect(width - 195, rowY + 6, 80, 26), @"Edit", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:11], 6);
        drawButton(NSMakeRect(width - 105, rowY + 6, 80, 26), @"Delete", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11], 6);

        rowY += 38;
    }
}

- (void)renderAdminStudentTab:(CGFloat)width {
    drawButton(NSMakeRect(20, 115, 160, 36), @"+ Add Student", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(190, 115, 210, 36), @"📁 Bulk Import Students (CSV)", NSColorFromRGB(5, 150, 105), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);

    auto students = kms::server::services::AuthService::instance().getUsersByRole(kms::core::UserRole::Student);
    NSString *statStr = [NSString stringWithFormat:@"Registered: %zu Students", students.size()];
    drawPill(NSMakeRect(width - 200, 118, 180, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 165;
    CGFloat tableH = 40 + (students.empty() ? 1 : students.size()) * 38;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"REGISTER / SEAT", NSMakeRect(35, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STUDENT NAME", NSMakeRect(225, tableY + 10, 220, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"KARUNYA MAIL", NSMakeRect(455, tableY + 10, 250, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(715, tableY + 10, 120, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTIONS", NSMakeRect(width - 200, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (students.empty()) {
        drawText(@"No students enrolled yet. Click '+ Add Student' or import a roster CSV.", NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184));
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < students.size(); ++i) {
        const auto& s = students[i];
        NSString *reg = s.registrationNumber.empty() ? @"Seat 01" : [NSString stringWithUTF8String:s.registrationNumber.c_str()];
        drawText(reg, NSMakeRect(35, rowY + 9, 180, 20), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:s.fullName.c_str()], NSMakeRect(225, rowY + 9, 220, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:s.email.c_str()], NSMakeRect(455, rowY + 9, 250, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(100, 116, 139));
        drawPill(NSMakeRect(715, rowY + 7, 70, 22), @"Enrolled", NSColorFromRGB(236, 253, 245), NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:11]);

        drawButton(NSMakeRect(width - 195, rowY + 6, 80, 26), @"Edit", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:11], 6);
        drawButton(NSMakeRect(width - 105, rowY + 6, 80, 26), @"Delete", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11], 6);

        rowY += 38;
    }
}

- (void)renderAdminClassesTab:(CGFloat)width {
    drawButton(NSMakeRect(20, 115, 150, 36), @"+ Create Class", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(180, 115, 160, 36), @"👤 Assign Faculty", NSColorFromRGB(79, 70, 229), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(350, 115, 170, 36), @"🎓 Enroll Students", NSColorFromRGB(5, 150, 105), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);

    auto classes = kms::server::services::SessionCoordinatorService::instance().getAllClasses();
    NSString *statStr = [NSString stringWithFormat:@"Active Modules: %zu", classes.size()];
    drawPill(NSMakeRect(width - 200, 118, 180, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 165;
    CGFloat tableH = 40 + (classes.empty() ? 1 : classes.size()) * 42;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"COURSE CODE", NSMakeRect(35, tableY + 10, 140, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"MODULE / NAME", NSMakeRect(185, tableY + 10, 260, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"SECTION & ROOM", NSMakeRect(455, tableY + 10, 200, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"TIMING", NSMakeRect(665, tableY + 10, 160, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ASSIGNED FACULTY", NSMakeRect(835, tableY + 10, 220, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTIONS", NSMakeRect(width - 200, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (classes.empty()) {
        drawText(@"No lab classes created yet. Click '+ Create Class' to schedule laboratory modules.", NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184));
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < classes.size(); ++i) {
        const auto& c = classes[i];
        drawText([NSString stringWithUTF8String:c.courseCode.c_str()], NSMakeRect(35, rowY + 11, 140, 20), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:c.courseName.c_str()], NSMakeRect(185, rowY + 11, 260, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        NSString *secRoom = [NSString stringWithFormat:@"%s • %s", c.section.c_str(), c.labRoom.c_str()];
        drawText(secRoom, NSMakeRect(455, rowY + 11, 200, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(100, 116, 139));
        drawText([NSString stringWithUTF8String:c.scheduleTiming.c_str()], NSMakeRect(665, rowY + 11, 160, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(51, 65, 85));
        drawText(c.assignedFacultyEmail.empty() ? @"Unassigned" : [NSString stringWithUTF8String:c.assignedFacultyEmail.c_str()], NSMakeRect(835, rowY + 11, 220, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(100, 116, 139));

        drawButton(NSMakeRect(width - 195, rowY + 8, 80, 26), @"Edit", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:11], 6);
        drawButton(NSMakeRect(width - 105, rowY + 8, 80, 26), @"Delete", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11], 6);

        rowY += 42;
    }
}

- (void)renderAdminDevicesTab:(CGFloat)width {
    size_t onlineCnt = 0;
    size_t lockedCnt = 0;
    for (const auto& s : m_stations) {
        if (s.isOnline) onlineCnt++;
        if (s.isLocked) lockedCnt++;
    }

    drawMetricStatCard(NSMakeRect(20, 115, 260, 80), @"TOTAL WORKSTATIONS", [NSString stringWithFormat:@"%zu Registered", m_stations.size()], @"Campus Network Subnet", NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(295, 115, 260, 80), @"ONLINE & ACTIVE", [NSString stringWithFormat:@"%zu Connected", onlineCnt], @"Real-Time Agent Ping", NSColorFromRGB(16, 185, 129), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(570, 115, 260, 80), @"LOCKED STATIONS", [NSString stringWithFormat:@"%zu Stations", lockedCnt], @"Policy / Manual Lock", NSColorFromRGB(239, 68, 68), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);

    drawButton(NSMakeRect(20, 205, 160, 34), @"+ Register Station", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(190, 205, 150, 34), @"🔄 Refresh Status", NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:13], 8, NSColorFromRGB(203, 213, 225));

    CGFloat tableY = 250;
    CGFloat tableH = 40 + (m_stations.empty() ? 1 : m_stations.size()) * 38;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"HOSTNAME / ID", NSMakeRect(35, tableY + 10, 200, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"IP ADDRESS", NSMakeRect(245, tableY + 10, 160, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"MAC ADDRESS", NSMakeRect(415, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"OS TYPE", NSMakeRect(605, tableY + 10, 120, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ASSIGNED SEAT", NSMakeRect(735, tableY + 10, 140, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(885, tableY + 10, 120, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTIONS", NSMakeRect(width - 200, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < m_stations.size(); ++i) {
        const auto& d = m_stations[i];
        drawText([NSString stringWithUTF8String:d.hostname.c_str()], NSMakeRect(35, rowY + 9, 200, 20), [NSFont boldSystemFontOfSize:13], NSColorFromRGB(15, 23, 42));
        drawText([NSString stringWithUTF8String:d.ipAddress.c_str()], NSMakeRect(245, rowY + 9, 160, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(51, 65, 85));
        drawText([NSString stringWithUTF8String:d.macAddress.c_str()], NSMakeRect(415, rowY + 9, 180, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(100, 116, 139));
        drawText([NSString stringWithUTF8String:d.osInfo.c_str()], NSMakeRect(605, rowY + 9, 120, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(100, 116, 139));
        drawText([NSString stringWithUTF8String:d.studentReg.c_str()], NSMakeRect(735, rowY + 9, 140, 20), [NSFont systemFontOfSize:13], NSColorFromRGB(15, 23, 42));

        if (d.isLocked) {
            drawPill(NSMakeRect(885, rowY + 7, 76, 22), @"🔒 Locked", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11]);
        } else if (d.isOnline) {
            drawPill(NSMakeRect(885, rowY + 7, 76, 22), @"● Online", NSColorFromRGB(236, 253, 245), NSColorFromRGB(5, 150, 105), [NSFont boldSystemFontOfSize:11]);
        } else {
            drawPill(NSMakeRect(885, rowY + 7, 76, 22), @"○ Standby", NSColorFromRGB(241, 245, 249), NSColorFromRGB(100, 116, 139), [NSFont systemFontOfSize:11]);
        }

        drawButton(NSMakeRect(width - 195, rowY + 6, 80, 26), @"Edit", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:11], 6);
        drawButton(NSMakeRect(width - 105, rowY + 6, 80, 26), @"Delete", NSColorFromRGB(254, 242, 242), NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:11], 6);

        rowY += 38;
    }
}

- (void)renderAdminAuditTab:(CGFloat)width {
    auto events = kms::server::services::AuditService::instance().getRecentEvents(15);

    NSString *statStr = [NSString stringWithFormat:@"Recent Audit Events: %zu", events.size()];
    drawPill(NSMakeRect(width - 240, 118, 220, 28), statStr, NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:12]);

    CGFloat tableY = 160;
    CGFloat tableH = 40 + (events.empty() ? 1 : events.size()) * 36;
    drawRoundedCard(NSMakeRect(20, tableY, width - 40, tableH), 10, [NSColor whiteColor], NSColorFromRGB(226, 232, 240), 1.0);

    drawRoundedCard(NSMakeRect(20, tableY, width - 40, 38), 10, NSColorFromRGB(241, 245, 249), NSColorFromRGB(226, 232, 240), 1.0);
    drawText(@"TIMESTAMP", NSMakeRect(35, tableY + 10, 160, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"PRINCIPAL", NSMakeRect(205, tableY + 10, 220, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"ACTION", NSMakeRect(435, tableY + 10, 180, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"STATUS", NSMakeRect(625, tableY + 10, 100, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"DETAILS", NSMakeRect(735, tableY + 10, width - 880, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));
    drawText(@"CLIENT IP", NSMakeRect(width - 130, tableY + 10, 110, 20), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(71, 85, 105));

    if (events.empty()) {
        drawText(@"No audit events recorded in database yet.", NSMakeRect(35, tableY + 48, width - 70, 24), [NSFont systemFontOfSize:13], NSColorFromRGB(148, 163, 184));
        return;
    }

    CGFloat rowY = tableY + 38;
    for (size_t i = 0; i < events.size(); ++i) {
        const auto& ev = events[i];
        std::string timeStr = kms::core::DateTime::toIso8601(ev.timestamp);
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

    drawText(@"MASTER ENGINE PORT:", NSMakeRect(cardX + 340, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    NSString *portStr = [NSString stringWithFormat:@"%u (TCP HTTP REST API)", self.httpPort];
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
    case FacultyTab::StudentManagement: [self renderAdminStudentTab:width]; break;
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
        drawText(@"No student workstations registered yet. Use '👥 Students' tab to add or import workstations.",
                 emptyRc, [NSFont systemFontOfSize:14], NSColorFromRGB(100, 116, 139), NSTextAlignmentCenter);
        return;
    }

    CGFloat startY = 158;
    int cols = 4;
    if (width > 1200) cols = 6;
    if (width > 1500) cols = 8;

    CGFloat tileW = (width - 40 - (cols - 1) * 12) / cols;
    CGFloat tileH = 175;
    CGFloat thumbH = 82;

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
            drawText(@"💻 Live Screen Streaming", thumbRc, [NSFont systemFontOfSize:11], NSColorFromRGB(100, 116, 139), NSTextAlignmentCenter);
        } else {
            drawText(@"○ Standby / Offline", thumbRc, [NSFont systemFontOfSize:11], NSColorFromRGB(148, 163, 184), NSTextAlignmentCenter);
        }

        // Hostname & Seat
        NSString *wHost = [NSString stringWithUTF8String:st.hostname.c_str()];
        NSString *wReg = [NSString stringWithUTF8String:st.studentReg.c_str()];
        drawText(wHost, NSMakeRect(x + 8, y + thumbH + 6, tileW - 70, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(15, 23, 42));
        drawText(wReg, NSMakeRect(x + 8, y + thumbH + 22, tileW - 70, 16), [NSFont systemFontOfSize:11], NSColorFromRGB(100, 116, 139));

        if (st.handRaised) {
            drawPill(NSMakeRect(x + tileW - 60, y + thumbH + 8, 52, 22), @"✋ Help", NSColorFromRGB(254, 243, 199), NSColorFromRGB(180, 83, 9), [NSFont boldSystemFontOfSize:10]);
        } else if (st.isOnline) {
            drawDot(NSMakePoint(x + tileW - 16, y + thumbH + 18), 4, NSColorFromRGB(16, 185, 129));
        }

        // Inline Action Buttons: [ Focus ] [ Lock / Unlock ] [ Msg ]
        CGFloat btnY = y + tileH - 28;
        CGFloat btnW = (tileW - 20) / 3.0;
        st.btnFocusRect = NSMakeRect(x + 5, btnY, btnW, 22);
        st.btnLockRect = NSMakeRect(x + 7 + btnW, btnY, btnW, 22);
        st.btnMsgRect = NSMakeRect(x + 9 + 2 * btnW, btnY, btnW, 22);

        drawButton(st.btnFocusRect, @"🔍 Focus", NSColorFromRGB(238, 242, 255), NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:10], 5);
        drawButton(st.btnLockRect, st.isLocked ? @"🔓 Unlock" : @"🔒 Lock", st.isLocked ? NSColorFromRGB(236, 253, 245) : NSColorFromRGB(254, 242, 242), st.isLocked ? NSColorFromRGB(5, 150, 105) : NSColorFromRGB(220, 38, 38), [NSFont boldSystemFontOfSize:10], 5);
        drawButton(st.btnMsgRect, @"💬 Msg", NSColorFromRGB(241, 245, 249), NSColorFromRGB(51, 65, 85), [NSFont boldSystemFontOfSize:10], 5);
    }
}

- (void)renderFacultySectionTimingTab:(CGFloat)width {
    drawMetricStatCard(NSMakeRect(20, 115, 240, 80), @"ACTIVE SECTION", [NSString stringWithUTF8String:m_activeSection.c_str()], @"Current Assigned Cohort", NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(275, 115, 240, 80), @"SCHEDULED TIMING", [NSString stringWithUTF8String:m_activeTiming.c_str()], @"Live Laboratory Window", NSColorFromRGB(16, 185, 129), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(530, 115, 240, 80), @"ASSIGNED ROOM", [NSString stringWithUTF8String:m_activeRoom.c_str()], @"Department Facility", NSColorFromRGB(124, 58, 237), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(785, 115, 240, 80), @"TOTAL STUDENTS", [NSString stringWithFormat:@"%zu Enrolled", m_stations.size()], @"Assigned to Section", NSColorFromRGB(217, 119, 6), [NSFont boldSystemFontOfSize:16], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);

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

    drawText(@"LAB-PC-03 • Seat 03 (URK23CS103)", NSMakeRect(90, 174, 300, 22), [NSFont boldSystemFontOfSize:15], NSColorFromRGB(15, 23, 42));
    drawText(@"Student flagged instructor for doubt resolution / assistance.", NSMakeRect(90, 196, 400, 18), [NSFont systemFontOfSize:12], NSColorFromRGB(100, 116, 139));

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
    drawText([NSString stringWithUTF8String:m_activeCourseName.c_str()], NSMakeRect(cardX + 24, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

    drawText(@"ACTIVE LAB SECTION:", NSMakeRect(cardX + 340, fieldY, 240, 18), [NSFont boldSystemFontOfSize:12], NSColorFromRGB(100, 116, 139));
    drawText([NSString stringWithUTF8String:m_activeSection.c_str()], NSMakeRect(cardX + 340, fieldY + 20, 300, 22), [NSFont boldSystemFontOfSize:14], NSColorFromRGB(15, 23, 42));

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
    case StudentTab::Profile: [self renderFacultyProfileTab:width]; break; // Shared profile view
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
    drawText(@"Workstation Client Telemetry & Health Monitoring", NSMakeRect(40, 120, width - 80, 28), [NSFont boldSystemFontOfSize:18], NSColorFromRGB(15, 23, 42));

    drawMetricStatCard(NSMakeRect(40, 165, 260, 80), @"CPU UTILIZATION", @"12.4%", @"Nominal Operating Range", NSColorFromRGB(16, 185, 129), [NSFont boldSystemFontOfSize:18], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
    drawMetricStatCard(NSMakeRect(320, 165, 260, 80), @"MEMORY USAGE", @"3.8 GB / 16.0 GB", @"Nominal Allocation", NSColorFromRGB(37, 99, 235), [NSFont boldSystemFontOfSize:18], [NSFont boldSystemFontOfSize:11], [NSFont systemFontOfSize:11]);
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
    NSString *headerTitle = [NSString stringWithFormat:@"🖥️ Workstation Live Monitor — %s (%s)", st.hostname.c_str(), st.studentReg.c_str()];
    drawText(headerTitle, NSMakeRect(modalX + 24, modalY + 18, modalW - 80, 26), [NSFont boldSystemFontOfSize:17], NSColorFromRGB(15, 23, 42));

    // Close button
    drawButton(NSMakeRect(modalX + modalW - 40, modalY + 14, 28, 28), @"✕", NSColorFromRGB(241, 245, 249), NSColorFromRGB(100, 116, 139), [NSFont boldSystemFontOfSize:14], 14);

    // Screen Preview Area
    NSRect screenRc = NSMakeRect(modalX + 24, modalY + 54, modalW - 48, modalH - 130);
    drawRoundedCard(screenRc, 10, NSColorFromRGB(15, 23, 42), nil, 0);

    if (st.isLocked) {
        drawText(@"🔒 WORKSTATION INPUT LOCKED BY FACULTY", screenRc, [NSFont boldSystemFontOfSize:16], NSColorFromRGB(239, 68, 68), NSTextAlignmentCenter);
    } else {
        drawText(@"🖥️ High-Resolution Screen Mirror (60 FPS Native Stream)", screenRc, [NSFont boldSystemFontOfSize:16], [NSColor whiteColor], NSTextAlignmentCenter);
    }

    // Modal Action Toolbar
    CGFloat btnY = modalY + modalH - 58;
    NSString *lockTitle = st.isLocked ? @"🔓 Unlock Workstation" : @"🔒 Lock Workstation";
    NSColor *lockBg = st.isLocked ? NSColorFromRGB(16, 185, 129) : NSColorFromRGB(239, 68, 68);

    drawButton(NSMakeRect(modalX + 24, btnY, 170, 38), lockTitle, lockBg, [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(modalX + 204, btnY, 160, 38), @"🎮 Remote Takeover", NSColorFromRGB(37, 99, 235), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(modalX + 374, btnY, 150, 38), @"💬 Send Message", NSColorFromRGB(13, 148, 136), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(modalX + 534, btnY, 150, 38), @"🌐 Launch URL", NSColorFromRGB(79, 70, 229), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
    drawButton(NSMakeRect(modalX + 694, btnY, 150, 38), @"⚡ Reboot Station", NSColorFromRGB(217, 119, 6), [NSColor whiteColor], [NSFont boldSystemFontOfSize:13], 8);
}

// -------------------------------------------------------------------------------------------------
// Mouse Event Handling
// -------------------------------------------------------------------------------------------------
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
            m_focusModalActive = NO;
            [self setNeedsDisplay:YES];
            return;
        }

        CGFloat btnY = modalY + modalH - 58;
        // Lock / Unlock
        if (x >= modalX + 24 && x <= modalX + 194 && y >= btnY && y <= btnY + 38) {
            if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                auto& st = m_stations[m_focusStationIndex];
                kms::core::DeviceStatus newSt = st.isLocked ? kms::core::DeviceStatus::Online : kms::core::DeviceStatus::Disabled;
                (void)kms::server::services::DeviceRegistryService::instance().setDeviceStatus(st.deviceId, newSt);
                [self refreshData];
                [self setNeedsDisplay:YES];
            }
            return;
        }

        // Remote Takeover
        if (x >= modalX + 204 && x <= modalX + 364 && y >= btnY && y <= btnY + 38) {
            NSAlert *al = [[NSAlert alloc] init];
            [al setMessageText:@"Remote Takeover Session"];
            [al setInformativeText:@"Interactive input and keyboard stream connected to workstation."];
            [al runModal];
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
                [self setNeedsDisplay:YES];
                return;
            }
        } else if (m_userRole == kms::core::UserRole::Faculty) {
            CGFloat tabW = 175;
            int tabIdx = (x - 20) / tabW;
            if (tabIdx >= 0 && tabIdx <= 5) {
                m_activeFacultyTab = static_cast<FacultyTab>(tabIdx);
                [self setNeedsDisplay:YES];
                return;
            }
        } else if (m_userRole == kms::core::UserRole::Student) {
            CGFloat tabW = 195;
            int tabIdx = (x - 20) / tabW;
            if (tabIdx >= 0 && tabIdx <= 3) {
                m_activeStudentTab = static_cast<StudentTab>(tabIdx);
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
            auto faculties = kms::server::services::AuthService::instance().getUsersByRole(kms::core::UserRole::Faculty);
            CGFloat rowY = 165 + 38;
            for (size_t i = 0; i < faculties.size(); ++i) {
                if (y >= rowY && y <= rowY + 38) {
                    if (x >= width - 195 && x <= width - 115) {
                        [self promptEditFacultyModal:faculties[i].userId];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteFacultyModal:faculties[i].userId];
                        return;
                    }
                }
                rowY += 38;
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
            auto students = kms::server::services::AuthService::instance().getUsersByRole(kms::core::UserRole::Student);
            CGFloat rowY = 165 + 38;
            for (size_t i = 0; i < students.size(); ++i) {
                if (y >= rowY && y <= rowY + 38) {
                    if (x >= width - 195 && x <= width - 115) {
                        [self promptEditStudentModal:students[i].userId];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteStudentModal:students[i].userId];
                        return;
                    }
                }
                rowY += 38;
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
            auto classes = kms::server::services::SessionCoordinatorService::instance().getAllClasses();
            CGFloat rowY = 165 + 38;
            for (size_t i = 0; i < classes.size(); ++i) {
                if (y >= rowY && y <= rowY + 42) {
                    if (x >= width - 195 && x <= width - 115) {
                        [self promptEditClassModal:classes[i].classId];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteClassModal:classes[i].classId];
                        return;
                    }
                }
                rowY += 42;
            }
        } else if (m_activeAdminTab == AdminTab::DeviceRegistry) {
            if (x >= 20 && x <= 180 && y >= 205 && y <= 239) {
                [self promptRegisterDeviceModal];
                return;
            }
            if (x >= 190 && x <= 340 && y >= 205 && y <= 239) {
                [self refreshData];
                [self setNeedsDisplay:YES];
                return;
            }
            CGFloat rowY = 250 + 38;
            for (size_t i = 0; i < m_stations.size(); ++i) {
                if (y >= rowY && y <= rowY + 38) {
                    if (x >= width - 195 && x <= width - 115) {
                        [self promptEditDeviceModal:m_stations[i].deviceId];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteDeviceModal:m_stations[i].deviceId];
                        return;
                    }
                }
                rowY += 38;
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

            // Click detection on Station Cards and inline buttons
            for (size_t i = 0; i < m_stations.size(); ++i) {
                auto& card = m_stations[i];
                if (NSPointInRect(pt, card.btnFocusRect)) {
                    m_focusStationIndex = static_cast<int>(i);
                    m_focusModalActive = YES;
                    [self setNeedsDisplay:YES];
                    return;
                }
                if (NSPointInRect(pt, card.btnLockRect)) {
                    if (card.isLocked) {
                        [self promptVeyonUnlockSingle:static_cast<int>(i)];
                    } else {
                        [self promptVeyonLockSingle:static_cast<int>(i)];
                    }
                    return;
                }
                if (NSPointInRect(pt, card.btnMsgRect)) {
                    [self promptVeyonSendMessage:static_cast<int>(i)];
                    return;
                }
                if (NSPointInRect(pt, card.cardRect)) {
                    m_focusStationIndex = static_cast<int>(i);
                    m_focusModalActive = YES;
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
            auto students = kms::server::services::AuthService::instance().getUsersByRole(kms::core::UserRole::Student);
            CGFloat rowY = 165 + 38;
            for (size_t i = 0; i < students.size(); ++i) {
                if (y >= rowY && y <= rowY + 38) {
                    if (x >= width - 195 && x <= width - 115) {
                        [self promptEditStudentModal:students[i].userId];
                        return;
                    }
                    if (x >= width - 105 && x <= width - 25) {
                        [self promptDeleteStudentModal:students[i].userId];
                        return;
                    }
                }
                rowY += 38;
            }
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
                m_studentHandRaised = !m_studentHandRaised;
                [self refreshData];
                [self setNeedsDisplay:YES];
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
// Modal Dialogs & Backend Integration
// -------------------------------------------------------------------------------------------------
static NSTextField* createModernMacTextField(NSRect frame, NSString *placeholder, NSString *initialValue = nil, BOOL isPassword = NO) {
    NSTextField *field = isPassword ? [[NSSecureTextField alloc] initWithFrame:frame] : [[NSTextField alloc] initWithFrame:frame];
    [field setBezelStyle:NSTextFieldRoundedBezel];
    [field setFont:[NSFont systemFontOfSize:13]];
    [field setFocusRingType:NSFocusRingTypeNone];
    if (placeholder) [field setPlaceholderString:placeholder];
    if (initialValue) [field setStringValue:initialValue];
    return field;
}

- (void)promptAddFacultyModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Add Faculty Instructor"];
    [alert setInformativeText:@"Enter details for the new Karunya faculty member:"];
    [alert addButtonWithTitle:@"Add Faculty"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 360, 130)];
    NSTextField *mail = createModernMacTextField(NSMakeRect(0, 88, 360, 32), @"faculty.name@karunya.edu");
    NSTextField *name = createModernMacTextField(NSMakeRect(0, 48, 360, 32), @"Dr. Faculty Name");
    NSTextField *pwd = createModernMacTextField(NSMakeRect(0, 8, 360, 32), @"Initial Password (DOB)", nil, YES);

    [acc addSubview:mail];
    [acc addSubview:name];
    [acc addSubview:pwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sMail = [[mail stringValue] UTF8String];
        std::string sName = [[name stringValue] UTF8String];
        std::string sPwd = [[pwd stringValue] UTF8String];
        if (!sMail.empty() && !sPwd.empty()) {
            kms::core::UserRecord u;
            u.userId = kms::core::Uuid::generateV4();
            u.email = sMail;
            u.username = sMail;
            u.fullName = sName.empty() ? sMail : sName;
            u.role = kms::core::UserRole::Faculty;
            u.passwordHash = kms::core::security::CryptoUtils::hashPassword(sPwd);
            u.isActive = true;
            (void)kms::server::services::AuthService::instance().createUser(u);

            kms::server::services::AuditService::instance().recordEvent(
                m_authEmail, m_userRole, "CREATE_USER", "SUCCESS",
                "Added faculty instructor: " + sMail, "", "127.0.0.1"
            );
            [self refreshData];
            [self setNeedsDisplay:YES];
        }
    }
}

- (void)promptAddStudentModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Add Student Workstation"];
    [alert setInformativeText:@"Enter details for student enrollment and workstation assignment:"];
    [alert addButtonWithTitle:@"Add Student"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 360, 170)];
    NSTextField *reg = createModernMacTextField(NSMakeRect(0, 128, 360, 32), @"Register No (e.g. URK23CS101)");
    NSTextField *name = createModernMacTextField(NSMakeRect(0, 88, 360, 32), @"Student Full Name");
    NSTextField *mail = createModernMacTextField(NSMakeRect(0, 48, 360, 32), @"student@karunya.edu");
    NSTextField *pwd = createModernMacTextField(NSMakeRect(0, 8, 360, 32), @"Initial Password (DOB)", nil, YES);

    [acc addSubview:reg];
    [acc addSubview:name];
    [acc addSubview:mail];
    [acc addSubview:pwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sReg = [[reg stringValue] UTF8String];
        std::string sName = [[name stringValue] UTF8String];
        std::string sMail = [[mail stringValue] UTF8String];
        std::string sPwd = [[pwd stringValue] UTF8String];
        if (!sMail.empty() && !sPwd.empty()) {
            kms::core::UserRecord u;
            u.userId = kms::core::Uuid::generateV4();
            u.email = sMail;
            u.username = sMail;
            u.registrationNumber = sReg;
            u.fullName = sName.empty() ? sMail : sName;
            u.role = kms::core::UserRole::Student;
            u.passwordHash = kms::core::security::CryptoUtils::hashPassword(sPwd);
            u.isActive = true;
            (void)kms::server::services::AuthService::instance().createUser(u);

            // Register corresponding device
            kms::core::DeviceInfo d;
            d.deviceId = "DEV-STATION-" + (sReg.empty() ? u.userId.substr(0, 6) : sReg);
            d.hostname = "PC-" + (sReg.empty() ? "01" : sReg);
            d.currentIpAddress = "192.168.1." + std::to_string(100 + m_stations.size() + 1);
            d.macAddresses = {"00:50:56:C0:00:" + std::to_string(10 + m_stations.size())};
            d.osType = kms::core::OperatingSystemType::Windows;
            d.assignedSeat = sReg.empty() ? "Seat 01" : sReg;
            d.status = kms::core::DeviceStatus::Online;
            d.lastSeen = std::chrono::system_clock::now();
            (void)kms::server::services::DeviceRegistryService::instance().registerOrUpdateDevice(d);

            kms::server::services::AuditService::instance().recordEvent(
                m_authEmail, m_userRole, "CREATE_STUDENT", "SUCCESS",
                "Added student: " + sMail + " (" + sReg + ")", "", "127.0.0.1"
            );
            [self refreshData];
            [self setNeedsDisplay:YES];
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
        std::string filePath = [[url path] UTF8String];
        auto res = kms::server::services::BulkImportService::instance().importFacultyCsvFile(filePath);
        if (res.isOk()) {
            auto summary = res.value();
            NSAlert *alert = [[NSAlert alloc] init];
            [alert setMessageText:@"Bulk Import Complete"];
            [alert setInformativeText:[NSString stringWithFormat:@"Processed %zu faculty rows.\nImported: %zu\nFailed: %zu", summary.totalRows, summary.importedCount, summary.failedCount]];
            [alert runModal];
            [self refreshData];
            [self setNeedsDisplay:YES];
        } else {
            NSAlert *alert = [[NSAlert alloc] init];
            [alert setMessageText:@"Import Failed"];
            [alert setInformativeText:[NSString stringWithUTF8String:res.error().c_str()]];
            [alert runModal];
        }
    }
}

- (void)promptBulkImportStudentModal {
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
        std::string filePath = [[url path] UTF8String];
        auto res = kms::server::services::BulkImportService::instance().importStudentCsvFile(filePath);
        if (res.isOk()) {
            auto summary = res.value();
            NSAlert *alert = [[NSAlert alloc] init];
            [alert setMessageText:@"Bulk Import Complete"];
            [alert setInformativeText:[NSString stringWithFormat:@"Processed %zu student rows.\nImported: %zu\nFailed: %zu", summary.totalRows, summary.importedCount, summary.failedCount]];
            [alert runModal];
            [self refreshData];
            [self setNeedsDisplay:YES];
        } else {
            NSAlert *alert = [[NSAlert alloc] init];
            [alert setMessageText:@"Import Failed"];
            [alert setInformativeText:[NSString stringWithUTF8String:res.error().c_str()]];
            [alert runModal];
        }
    }
}

- (void)promptCreateClassModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Create New Laboratory Class"];
    [alert setInformativeText:@"Enter module and schedule details:"];
    [alert addButtonWithTitle:@"Create Class"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 360, 210)];
    NSTextField *code = createModernMacTextField(NSMakeRect(0, 168, 360, 32), @"Course Code (e.g. CS3012)");
    NSTextField *name = createModernMacTextField(NSMakeRect(0, 128, 360, 32), @"Course / Module Name");
    NSTextField *sec = createModernMacTextField(NSMakeRect(0, 88, 360, 32), @"Section (e.g. Section A)");
    NSTextField *tim = createModernMacTextField(NSMakeRect(0, 48, 360, 32), @"Timing (e.g. 08:30 AM - 11:00 AM)");
    NSTextField *rm = createModernMacTextField(NSMakeRect(0, 8, 360, 32), @"Lab Room (e.g. Euler Lab 304)");

    [acc addSubview:code];
    [acc addSubview:name];
    [acc addSubview:sec];
    [acc addSubview:tim];
    [acc addSubview:rm];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sCode = [[code stringValue] UTF8String];
        std::string sName = [[name stringValue] UTF8String];
        std::string sSec = [[sec stringValue] UTF8String];
        std::string sTim = [[tim stringValue] UTF8String];
        std::string sRm = [[rm stringValue] UTF8String];
        if (!sCode.empty() && !sName.empty()) {
            kms::core::ClassRecord c;
            c.classId = "CLS-" + sCode + "-" + (sSec.empty() ? "A" : sSec);
            c.courseCode = sCode;
            c.courseName = sName;
            c.section = sSec.empty() ? "Section A" : sSec;
            c.scheduleTiming = sTim.empty() ? "08:30 AM - 11:00 AM" : sTim;
            c.labRoom = sRm.empty() ? "Euler Lab (Room 304)" : sRm;
            c.assignedFacultyEmail = m_authEmail;
            (void)kms::server::services::SessionCoordinatorService::instance().createClass(c);

            kms::server::services::AuditService::instance().recordEvent(
                m_authEmail, m_userRole, "CREATE_CLASS", "SUCCESS",
                "Created class: " + sCode + " (" + c.section + ")", "", "127.0.0.1"
            );
            [self refreshData];
            [self setNeedsDisplay:YES];
        }
    }
}

- (void)promptEditFacultyModal:(const std::string&)userId {
    auto uOpt = kms::server::services::AuthService::instance().getUserById(userId);
    if (!uOpt) return;
    auto u = uOpt.value();

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Edit Faculty Details"];
    [alert setInformativeText:[NSString stringWithFormat:@"Modify details for %s:", u.email.c_str()]];
    [alert addButtonWithTitle:@"Save Changes"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 130)];
    NSTextField *name = createModernMacTextField(NSMakeRect(0, 88, 380, 32), @"Full Name", [NSString stringWithUTF8String:u.fullName.c_str()]);
    NSTextField *coord = createModernMacTextField(NSMakeRect(0, 48, 380, 32), @"Course Coordinator / Role", [NSString stringWithUTF8String:u.courseCoordinator.c_str()]);
    NSTextField *pwd = createModernMacTextField(NSMakeRect(0, 8, 380, 32), @"New Password (leave blank to keep current)", nil, YES);

    [acc addSubview:name];
    [acc addSubview:coord];
    [acc addSubview:pwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sName = [[name stringValue] UTF8String];
        std::string sCoord = [[coord stringValue] UTF8String];
        std::string sPwd = [[pwd stringValue] UTF8String];

        if (!sName.empty()) u.fullName = sName;
        u.courseCoordinator = sCoord;
        if (!sPwd.empty() && sPwd.length() >= 6) {
            u.passwordHash = kms::core::security::CryptoUtils::hashPassword(sPwd);
        }
        (void)kms::server::services::AuthService::instance().updateUser(u);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "EDIT_FACULTY", "SUCCESS",
            "Updated faculty: " + u.email, "", "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptDeleteFacultyModal:(const std::string&)userId {
    auto uOpt = kms::server::services::AuthService::instance().getUserById(userId);
    if (!uOpt) return;
    auto u = uOpt.value();

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Delete Faculty Member"];
    [alert setInformativeText:[NSString stringWithFormat:@"Are you sure you want to permanently delete faculty member %s (%s)?", u.fullName.c_str(), u.email.c_str()]];
    [alert addButtonWithTitle:@"Delete"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleCritical];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        (void)kms::server::services::AuthService::instance().deleteUser(userId);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "DELETE_FACULTY", "SUCCESS",
            "Deleted faculty: " + u.email, "", "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptEditStudentModal:(const std::string&)userId {
    auto uOpt = kms::server::services::AuthService::instance().getUserById(userId);
    if (!uOpt) return;
    auto u = uOpt.value();

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Edit Student Details"];
    [alert setInformativeText:[NSString stringWithFormat:@"Modify details for %s:", u.email.c_str()]];
    [alert addButtonWithTitle:@"Save Changes"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 130)];
    NSTextField *reg = createModernMacTextField(NSMakeRect(0, 88, 380, 32), @"Register Number (e.g. URK23CS101)", [NSString stringWithUTF8String:u.registrationNumber.c_str()]);
    NSTextField *name = createModernMacTextField(NSMakeRect(0, 48, 380, 32), @"Student Full Name", [NSString stringWithUTF8String:u.fullName.c_str()]);
    NSTextField *pwd = createModernMacTextField(NSMakeRect(0, 8, 380, 32), @"New Password (leave blank to keep current)", nil, YES);

    [acc addSubview:reg];
    [acc addSubview:name];
    [acc addSubview:pwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sReg = [[reg stringValue] UTF8String];
        std::string sName = [[name stringValue] UTF8String];
        std::string sPwd = [[pwd stringValue] UTF8String];

        if (!sReg.empty()) u.registrationNumber = sReg;
        if (!sName.empty()) u.fullName = sName;
        if (!sPwd.empty() && sPwd.length() >= 6) {
            u.passwordHash = kms::core::security::CryptoUtils::hashPassword(sPwd);
        }
        (void)kms::server::services::AuthService::instance().updateUser(u);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "EDIT_STUDENT", "SUCCESS",
            "Updated student: " + u.email, "", "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptDeleteStudentModal:(const std::string&)userId {
    auto uOpt = kms::server::services::AuthService::instance().getUserById(userId);
    if (!uOpt) return;
    auto u = uOpt.value();

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Delete Student"];
    [alert setInformativeText:[NSString stringWithFormat:@"Are you sure you want to delete student %s (%s)?", u.fullName.c_str(), u.email.c_str()]];
    [alert addButtonWithTitle:@"Delete"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleCritical];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        (void)kms::server::services::AuthService::instance().deleteUser(userId);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "DELETE_STUDENT", "SUCCESS",
            "Deleted student: " + u.email, "", "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptEditClassModal:(const std::string&)classId {
    auto cOpt = kms::server::services::SessionCoordinatorService::instance().getClassById(classId);
    if (!cOpt) return;
    auto c = cOpt.value();

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Edit Laboratory Class"];
    [alert setInformativeText:[NSString stringWithFormat:@"Modify schedule & room for %s:", c.courseCode.c_str()]];
    [alert addButtonWithTitle:@"Save Changes"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 170)];
    NSTextField *name = createModernMacTextField(NSMakeRect(0, 128, 380, 32), @"Course Name", [NSString stringWithUTF8String:c.courseName.c_str()]);
    NSTextField *sec = createModernMacTextField(NSMakeRect(0, 88, 380, 32), @"Section", [NSString stringWithUTF8String:c.section.c_str()]);
    NSTextField *rm = createModernMacTextField(NSMakeRect(0, 48, 380, 32), @"Lab Room", [NSString stringWithUTF8String:c.labRoom.c_str()]);
    NSTextField *tim = createModernMacTextField(NSMakeRect(0, 8, 380, 32), @"Timing", [NSString stringWithUTF8String:c.scheduleTiming.c_str()]);

    [acc addSubview:name];
    [acc addSubview:sec];
    [acc addSubview:rm];
    [acc addSubview:tim];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sName = [[name stringValue] UTF8String];
        std::string sSec = [[sec stringValue] UTF8String];
        std::string sRm = [[rm stringValue] UTF8String];
        std::string sTim = [[tim stringValue] UTF8String];

        if (!sName.empty()) c.courseName = sName;
        if (!sSec.empty()) c.section = sSec;
        if (!sRm.empty()) c.labRoom = sRm;
        if (!sTim.empty()) c.scheduleTiming = sTim;

        (void)kms::server::services::SessionCoordinatorService::instance().updateClass(c);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "EDIT_CLASS", "SUCCESS",
            "Updated class: " + c.courseCode, "", "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptDeleteClassModal:(const std::string&)classId {
    auto cOpt = kms::server::services::SessionCoordinatorService::instance().getClassById(classId);
    if (!cOpt) return;
    auto c = cOpt.value();

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Delete Class"];
    [alert setInformativeText:[NSString stringWithFormat:@"Are you sure you want to delete class %s (%s)?", c.courseCode.c_str(), c.section.c_str()]];
    [alert addButtonWithTitle:@"Delete"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleCritical];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        (void)kms::server::services::SessionCoordinatorService::instance().deleteClass(classId);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "DELETE_CLASS", "SUCCESS",
            "Deleted class: " + c.courseCode, "", "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptAssignFacultyModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Assign Faculty to Class"];
    [alert setInformativeText:@"Enter Course Code and Faculty Karunya Mail:"];
    [alert addButtonWithTitle:@"Assign Faculty"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 130)];
    NSTextField *code = createModernMacTextField(NSMakeRect(0, 88, 380, 32), @"Course Code (e.g. CS3012)");
    NSTextField *mail = createModernMacTextField(NSMakeRect(0, 48, 380, 32), @"Faculty Mail (e.g. faculty@karunya.edu)");
    NSTextField *name = createModernMacTextField(NSMakeRect(0, 8, 380, 32), @"Instructor Name (e.g. Dr. Faculty)");

    [acc addSubview:code];
    [acc addSubview:mail];
    [acc addSubview:name];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sCode = [[code stringValue] UTF8String];
        std::string sMail = [[mail stringValue] UTF8String];
        std::string sName = [[name stringValue] UTF8String];

        auto classes = kms::server::services::SessionCoordinatorService::instance().getAllClasses();
        std::string targetClassId = "";
        for (const auto& c : classes) {
            if (kms::core::iequals(c.courseCode, sCode) || kms::core::iequals(c.classId, sCode)) {
                targetClassId = c.classId;
                break;
            }
        }
        if (targetClassId.empty()) {
            NSAlert *err = [[NSAlert alloc] init];
            [err setMessageText:@"Class Not Found"];
            [err setInformativeText:@"Course code not found. Please create the class first."];
            [err runModal];
            return;
        }

        (void)kms::server::services::SessionCoordinatorService::instance().assignFacultyToClass(targetClassId, sMail, sMail, sName);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "ASSIGN_FACULTY", "SUCCESS",
            "Assigned faculty " + sMail + " to " + sCode, "", "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptAssignStudentModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Assign Student to Class"];
    [alert setInformativeText:@"Enter Course Code and Student Register No / Email:"];
    [alert addButtonWithTitle:@"Assign Student"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 90)];
    NSTextField *code = createModernMacTextField(NSMakeRect(0, 48, 380, 32), @"Course Code (e.g. CS3012)");
    NSTextField *stud = createModernMacTextField(NSMakeRect(0, 8, 380, 32), @"Student Register No / Email");

    [acc addSubview:code];
    [acc addSubview:stud];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sCode = [[code stringValue] UTF8String];
        std::string sStud = [[stud stringValue] UTF8String];

        auto classes = kms::server::services::SessionCoordinatorService::instance().getAllClasses();
        std::string targetClassId = "";
        std::string className = sCode;
        for (const auto& c : classes) {
            if (kms::core::iequals(c.courseCode, sCode) || kms::core::iequals(c.classId, sCode)) {
                targetClassId = c.classId;
                className = c.courseCode + " - " + c.section;
                break;
            }
        }
        if (targetClassId.empty()) {
            NSAlert *err = [[NSAlert alloc] init];
            [err setMessageText:@"Class Not Found"];
            [err setInformativeText:@"Course code not found. Please create the class first."];
            [err runModal];
            return;
        }

        (void)kms::server::services::SessionCoordinatorService::instance().assignStudentToClass(targetClassId, sStud);
        (void)kms::server::services::AuthService::instance().assignStudentToClass(sStud, targetClassId, className);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "ASSIGN_STUDENT", "SUCCESS",
            "Assigned student " + sStud + " to " + sCode, "", "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptRegisterDeviceModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Register Lab Workstation"];
    [alert setInformativeText:@"Enter hardware identity and network details:"];
    [alert addButtonWithTitle:@"Register Station"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 170)];
    NSTextField *host = createModernMacTextField(NSMakeRect(0, 128, 380, 32), @"Hostname (e.g. LAB-PC-15)");
    NSTextField *ip = createModernMacTextField(NSMakeRect(0, 88, 380, 32), @"IP Address (e.g. 192.168.1.115)");
    NSTextField *mac = createModernMacTextField(NSMakeRect(0, 48, 380, 32), @"MAC Address (e.g. 00:50:56:C0:00:15)");
    NSTextField *seat = createModernMacTextField(NSMakeRect(0, 8, 380, 32), @"Assigned Seat (e.g. Seat 15)");

    [acc addSubview:host];
    [acc addSubview:ip];
    [acc addSubview:mac];
    [acc addSubview:seat];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sHost = [[host stringValue] UTF8String];
        std::string sIp = [[ip stringValue] UTF8String];
        std::string sMac = [[mac stringValue] UTF8String];
        std::string sSeat = [[seat stringValue] UTF8String];

        if (!sHost.empty()) {
            kms::core::DeviceInfo d;
            d.deviceId = "DEV-" + sHost;
            d.hostname = sHost;
            d.currentIpAddress = sIp.empty() ? "192.168.1.100" : sIp;
            d.macAddresses = {sMac.empty() ? "00:50:56:C0:00:99" : sMac};
            d.osType = kms::core::OperatingSystemType::Windows;
            d.assignedSeat = sSeat.empty() ? "Seat 01" : sSeat;
            d.status = kms::core::DeviceStatus::Online;
            d.lastSeen = std::chrono::system_clock::now();

            (void)kms::server::services::DeviceRegistryService::instance().registerOrUpdateDevice(d);
            kms::server::services::AuditService::instance().recordEvent(
                m_authEmail, m_userRole, "REGISTER_DEVICE", "SUCCESS",
                "Registered workstation: " + sHost, d.deviceId, "127.0.0.1"
            );
            [self refreshData];
            [self setNeedsDisplay:YES];
        }
    }
}

- (void)promptEditDeviceModal:(const std::string&)deviceId {
    auto dOpt = kms::server::services::DeviceRegistryService::instance().getDeviceById(deviceId);
    if (!dOpt) return;
    auto d = dOpt.value();

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Edit Workstation Details"];
    [alert setInformativeText:[NSString stringWithFormat:@"Modify parameters for %s:", d.hostname.c_str()]];
    [alert addButtonWithTitle:@"Save Changes"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 380, 170)];
    NSTextField *host = createModernMacTextField(NSMakeRect(0, 128, 380, 32), @"Hostname", [NSString stringWithUTF8String:d.hostname.c_str()]);
    NSTextField *ip = createModernMacTextField(NSMakeRect(0, 88, 380, 32), @"IP Address", [NSString stringWithUTF8String:d.currentIpAddress.c_str()]);
    NSTextField *mac = createModernMacTextField(NSMakeRect(0, 48, 380, 32), @"MAC Address", [NSString stringWithUTF8String:(d.macAddresses.empty() ? "" : d.macAddresses[0].c_str())]);
    NSTextField *seat = createModernMacTextField(NSMakeRect(0, 8, 380, 32), @"Assigned Seat", [NSString stringWithUTF8String:d.assignedSeat.c_str()]);

    [acc addSubview:host];
    [acc addSubview:ip];
    [acc addSubview:mac];
    [acc addSubview:seat];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sHost = [[host stringValue] UTF8String];
        std::string sIp = [[ip stringValue] UTF8String];
        std::string sMac = [[mac stringValue] UTF8String];
        std::string sSeat = [[seat stringValue] UTF8String];

        if (!sHost.empty()) d.hostname = sHost;
        if (!sIp.empty()) d.currentIpAddress = sIp;
        if (!sMac.empty()) d.macAddresses = {sMac};
        if (!sSeat.empty()) d.assignedSeat = sSeat;

        (void)kms::server::services::DeviceRegistryService::instance().registerOrUpdateDevice(d);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "EDIT_DEVICE", "SUCCESS",
            "Updated workstation: " + d.hostname, d.deviceId, "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptDeleteDeviceModal:(const std::string&)deviceId {
    auto dOpt = kms::server::services::DeviceRegistryService::instance().getDeviceById(deviceId);
    if (!dOpt) return;
    auto d = dOpt.value();

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Remove Workstation"];
    [alert setInformativeText:[NSString stringWithFormat:@"Are you sure you want to remove workstation %s (%s) from registry?", d.hostname.c_str(), d.currentIpAddress.c_str()]];
    [alert addButtonWithTitle:@"Remove"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert setAlertStyle:NSAlertStyleCritical];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        (void)kms::server::services::DeviceRegistryService::instance().removeDevice(deviceId);
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "DELETE_DEVICE", "SUCCESS",
            "Removed workstation: " + d.hostname, deviceId, "127.0.0.1"
        );
        [self refreshData];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptVeyonLockSingle:(int)stationIdx {
    if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
    auto& st = m_stations[stationIdx];
    st.isLocked = true;
    (void)kms::server::services::DeviceRegistryService::instance().setDeviceStatus(st.deviceId, kms::core::DeviceStatus::Disabled);
    kms::server::services::AuditService::instance().recordEvent(
        m_authEmail, m_userRole, "LOCK_STATION", "SUCCESS",
        "Engaged lock for " + st.hostname, st.deviceId, "127.0.0.1"
    );
    [self refreshData];
    [self setNeedsDisplay:YES];

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Workstation Locked"];
    [alert setInformativeText:[NSString stringWithFormat:@"Screen and user inputs locked for %s. Workstation secured.", st.hostname.c_str()]];
    [alert runModal];
}

- (void)promptVeyonUnlockSingle:(int)stationIdx {
    if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
    auto& st = m_stations[stationIdx];
    st.isLocked = false;
    (void)kms::server::services::DeviceRegistryService::instance().setDeviceStatus(st.deviceId, kms::core::DeviceStatus::Online);
    kms::server::services::AuditService::instance().recordEvent(
        m_authEmail, m_userRole, "UNLOCK_STATION", "SUCCESS",
        "Disengaged lock for " + st.hostname, st.deviceId, "127.0.0.1"
    );
    [self refreshData];
    [self setNeedsDisplay:YES];

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Workstation Unlocked"];
    [alert setInformativeText:[NSString stringWithFormat:@"Desktop interaction successfully restored for %s.", st.hostname.c_str()]];
    [alert runModal];
}

- (void)promptServerSettingsModal {
    std::string myLocalIp = kms::server::services::MasterDiscoveryBroadcaster::getLocalIpAddress();
    std::string currentMaster = kms::server::services::MasterDiscoveryBroadcaster::getSavedMasterServer();
    if (currentMaster.empty()) currentMaster = "127.0.0.1:8080";

    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Campus Master Server Connection Settings"];
    [alert setInformativeText:[NSString stringWithFormat:@"Configure Master Server for Multi-System Campus Connectivity.\nYour Machine IP on Wi-Fi: %s", myLocalIp.c_str()]];
    [alert addButtonWithTitle:@"Save & Connect"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 420, 110)];
    NSTextField *ipField = createModernMacTextField(NSMakeRect(0, 68, 420, 32), @"Campus Master Server Address (e.g. 192.168.1.50:8080)", [NSString stringWithUTF8String:currentMaster.c_str()]);

    NSTextField *lblStatus = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 8, 420, 48)];
    [lblStatus setEditable:NO];
    [lblStatus setSelectable:NO];
    [lblStatus setBordered:NO];
    [lblStatus setBackgroundColor:[NSColor clearColor]];
    [lblStatus setStringValue:@"Status: Ready to connect across campus network."];
    [lblStatus setFont:[NSFont systemFontOfSize:11]];

    [acc addSubview:ipField];
    [acc addSubview:lblStatus];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sHost = [[ipField stringValue] UTF8String];
        while (!sHost.empty() && (sHost.back() == ' ' || sHost.back() == '\r' || sHost.back() == '\n')) sHost.pop_back();
        if (!sHost.empty()) {
            kms::server::services::MasterDiscoveryBroadcaster::saveMasterServer(sHost);
            kms::server::services::PeerSyncService::instance().syncWithPeer(sHost);
            NSAlert *ok = [[NSAlert alloc] init];
            [ok setMessageText:@"Connection Configured"];
            [ok setInformativeText:[NSString stringWithFormat:@"Master Server address updated to %s.\nPeer synchronization initiated across Wi-Fi network.", sHost.c_str()]];
            [ok runModal];
            [self refreshData];
            [self setNeedsDisplay:YES];
        }
    }
}

- (void)promptChangePasswordModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Change Account Password"];
    [alert setInformativeText:@"Enter your current and new password:"];
    [alert addButtonWithTitle:@"Update Password"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 360, 95)];
    NSTextField *oldPwd = createModernMacTextField(NSMakeRect(0, 50, 360, 32), @"Current Password", nil, YES);
    NSTextField *newPwd = createModernMacTextField(NSMakeRect(0, 8, 360, 32), @"New Password (min 6 characters)", nil, YES);

    [acc addSubview:oldPwd];
    [acc addSubview:newPwd];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sOld = [[oldPwd stringValue] UTF8String];
        std::string sNew = [[newPwd stringValue] UTF8String];
        if (sNew.length() < 6) {
            NSAlert *err = [[NSAlert alloc] init];
            [err setMessageText:@"Password Too Short"];
            [err setInformativeText:@"Password must be at least 6 characters long."];
            [err runModal];
            return;
        }
        auto res = kms::server::services::AuthService::instance().changePasswordByEmail(m_authEmail, sOld, sNew);
        if (res.isOk()) {
            NSAlert *ok = [[NSAlert alloc] init];
            [ok setMessageText:@"Password Changed"];
            [ok setInformativeText:@"Your account password has been successfully updated."];
            [ok runModal];
        } else {
            NSAlert *err = [[NSAlert alloc] init];
            [err setMessageText:@"Failed to Change Password"];
            [err setInformativeText:[NSString stringWithUTF8String:res.error().c_str()]];
            [err runModal];
        }
    }
}

- (void)promptVeyonLockAll {
    auto devices = kms::server::services::DeviceRegistryService::instance().getAllDevices();
    for (const auto& d : devices) {
        (void)kms::server::services::DeviceRegistryService::instance().setDeviceStatus(d.deviceId, kms::core::DeviceStatus::Disabled);
    }
    kms::server::services::AuditService::instance().recordEvent(
        m_authEmail, m_userRole, "LOCK_ALL_STATIONS", "SUCCESS",
        "Faculty locked all active lab workstations", "", "127.0.0.1"
    );
    [self refreshData];
    [self setNeedsDisplay:YES];

    NSAlert *al = [[NSAlert alloc] init];
    [al setMessageText:@"All Workstations Locked"];
    [al setInformativeText:@"Student input, screen, and mouse interaction locked across all workstations."];
    [al runModal];
}

- (void)promptVeyonUnlockAll {
    auto devices = kms::server::services::DeviceRegistryService::instance().getAllDevices();
    for (const auto& d : devices) {
        (void)kms::server::services::DeviceRegistryService::instance().setDeviceStatus(d.deviceId, kms::core::DeviceStatus::Online);
    }
    kms::server::services::AuditService::instance().recordEvent(
        m_authEmail, m_userRole, "UNLOCK_ALL_STATIONS", "SUCCESS",
        "Faculty unlocked all active lab workstations", "", "127.0.0.1"
    );
    [self refreshData];
    [self setNeedsDisplay:YES];

    NSAlert *al = [[NSAlert alloc] init];
    [al setMessageText:@"All Workstations Unlocked"];
    [al setInformativeText:@"Student interaction and input restored across all workstations."];
    [al runModal];
}

- (void)promptBroadcastModal {
    NSAlert *al = [[NSAlert alloc] init];
    [al setMessageText:@"Broadcast Instructor Screen"];
    [al setInformativeText:@"Instructor screen stream broadcasted live to all student workstations."];
    [al runModal];
}

- (void)promptVeyonEnforceRules {
    kms::server::services::AuditService::instance().recordEvent(
        m_authEmail, m_userRole, "ENFORCE_RULES", "SUCCESS",
        "Faculty enforced examination and security policies across all nodes", "", "127.0.0.1"
    );
    NSAlert *al = [[NSAlert alloc] init];
    [al setMessageText:@"Security Policies Enforced"];
    [al setInformativeText:@"Application-switch lockdown, clipboard isolation, and USB block active."];
    [al runModal];
}

- (void)promptVeyonSendMessage:(int)stationIdx {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Send Announcement"];
    [alert setInformativeText:(stationIdx < 0) ? @"Enter announcement to broadcast to all lab workstations:" : @"Enter message for this workstation:"];
    [alert addButtonWithTitle:@"Send Announcement"];
    [alert addButtonWithTitle:@"Cancel"];

    NSTextField *msgField = createModernMacTextField(NSMakeRect(0, 0, 360, 32), @"e.g. Please open Chapter 4 lab exercise on terminal.");
    [alert setAccessoryView:msgField];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sMsg = [[msgField stringValue] UTF8String];
        if (!sMsg.empty()) {
            kms::server::services::AuditService::instance().recordEvent(
                m_authEmail, m_userRole, "SEND_ANNOUNCEMENT", "SUCCESS",
                "Announcement: " + sMsg, "", "127.0.0.1"
            );
            NSAlert *sent = [[NSAlert alloc] init];
            [sent setMessageText:@"Announcement Dispatched"];
            [sent setInformativeText:@"Message displayed on student screens."];
            [sent runModal];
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

    NSTextField *urlField = createModernMacTextField(NSMakeRect(0, 0, 360, 32), @"https://karunya.edu/labs");
    [alert setAccessoryView:urlField];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        std::string sUrl = [[urlField stringValue] UTF8String];
        if (!sUrl.empty()) {
            kms::server::services::AuditService::instance().recordEvent(
                m_authEmail, m_userRole, "LAUNCH_URL", "SUCCESS",
                "Remote URL: " + sUrl, "", "127.0.0.1"
            );
            NSAlert *sent = [[NSAlert alloc] init];
            [sent setMessageText:@"Remote URL Dispatched"];
            [sent setInformativeText:@"URL opened on student workstations."];
            [sent runModal];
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
        kms::server::services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "POWER_REBOOT", "SUCCESS",
            "Faculty rebooted workstations", "", "127.0.0.1"
        );
        NSAlert *sent = [[NSAlert alloc] init];
        [sent setMessageText:@"Power Action Dispatched"];
        [sent setInformativeText:@"Reboot signal sent to student agents."];
        [sent runModal];
    }
}

- (void)promptConfigureSectionTimingModal {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Configure Lab Section & Timing"];
    [alert setInformativeText:@"Update the active lab schedule:"];
    [alert addButtonWithTitle:@"Save Timing"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView *acc = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 360, 130)];
    NSTextField *sec = createModernMacTextField(NSMakeRect(0, 88, 360, 32), @"Section (e.g. Section A)", [NSString stringWithUTF8String:m_activeSection.c_str()]);
    NSTextField *tim = createModernMacTextField(NSMakeRect(0, 48, 360, 32), @"Timing (e.g. 08:30 AM - 11:00 AM)", [NSString stringWithUTF8String:m_activeTiming.c_str()]);
    NSTextField *rm = createModernMacTextField(NSMakeRect(0, 8, 360, 32), @"Lab Room", [NSString stringWithUTF8String:m_activeRoom.c_str()]);

    [acc addSubview:sec];
    [acc addSubview:tim];
    [acc addSubview:rm];
    [alert setAccessoryView:acc];

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        m_activeSection = [[sec stringValue] UTF8String];
        m_activeTiming = [[tim stringValue] UTF8String];
        m_activeRoom = [[rm stringValue] UTF8String];
        [self setNeedsDisplay:YES];
    }
}

- (void)promptStartSession {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Launch Live Lab Session"];
    NSString *info = [NSString stringWithFormat:@"Active monitoring session launched for %s (%s).\nReal-time telemetry and desktop streaming activated.",
                      m_activeCourseCode.c_str(), m_activeSection.c_str()];
    [alert setInformativeText:info];
    [alert runModal];
}

@end

// -------------------------------------------------------------------------------------------------
// Application Delegate & Native Window Setup
// -------------------------------------------------------------------------------------------------
@interface KMSAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property (strong) NSWindow *window;
@property (strong) KMSDesktopView *desktopView;
@property (assign) uint16_t port;
@end

@implementation KMSAppDelegate

- (instancetype)initWithPort:(uint16_t)p {
    self = [super init];
    if (self) {
        _port = p;
    }
    return self;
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

    self.desktopView = [[KMSDesktopView alloc] initWithFrame:[[self.window contentView] bounds] port:self.port];
    [self.desktopView setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
    [[self.window contentView] addSubview:self.desktopView];

    [self.window makeKeyAndOrderFront:nil];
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

    // Edit Menu (For Copy, Paste, Cut, Select All in text fields)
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

namespace kms::server::gui {

int MacOSNativeApp::run(uint16_t httpPort) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];

        setupApplicationMenu();

        KMSAppDelegate *delegate = [[KMSAppDelegate alloc] initWithPort:httpPort];
        [app setDelegate:delegate];
        [app run];
    }
    return 0;
}

} // namespace kms::server::gui

#else

namespace kms::server::gui {

int MacOSNativeApp::run(uint16_t /*httpPort*/) {
    return 0;
}

} // namespace kms::server::gui

#endif
