#pragma once

#if defined(__OBJC__)
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/**
 * MacKmsApiClient: Native Foundation/NSURLSession HTTP REST API client for macOS.
 *
 * Provides asynchronous networking, JSON serialization, and server-authoritative
 * authentication and management calls for Karunya Monitoring System (KMS).
 */
@interface MacKmsApiClient : NSObject

@property (nonatomic, copy) NSString *serverHost;
@property (nonatomic, assign) uint16_t serverPort;
// Phase 10: explicit TLS state. NSURLSession validates the chain/hostname via
// the OS trust store; this flag only selects the https:// scheme (never a bypass).
@property (nonatomic, assign) BOOL useTls;
@property (nonatomic, copy, readonly) NSString *baseUrl;
@property (nonatomic, copy, readonly, nullable) NSString *authToken;
@property (nonatomic, copy, readonly, nullable) NSString *userId;
@property (nonatomic, copy, readonly, nullable) NSString *username;
@property (nonatomic, copy, readonly, nullable) NSString *userEmail;
@property (nonatomic, copy, readonly, nullable) NSString *userFullName;
@property (nonatomic, copy, readonly, nullable) NSString *userRole;
@property (nonatomic, assign, readonly) BOOL isAuthenticated;

+ (instancetype)sharedClient;

- (instancetype)initWithHost:(NSString *)host port:(uint16_t)port;
- (void)updateServerHost:(NSString *)host port:(uint16_t)port;
- (void)clearAuth;

// Health & Connectivity Check
- (void)checkHealthWithHost:(NSString *)host
                       port:(uint16_t)port
                 completion:(void (^)(BOOL online, NSDictionary * _Nullable healthData, NSString *statusString))completion;

- (void)checkHealth:(void (^)(BOOL online, NSDictionary * _Nullable healthData, NSString *statusString))completion;

// Authentication
// Phase 2 (KMS-D-010): first-run bootstrap for the macOS console.
- (void)setupAdminWithEmail:(NSString *)email
                   password:(NSString *)password
                   fullName:(NSString *)fullName
                 completion:(void (^)(BOOL success, NSString * _Nullable errorMessage, NSInteger statusCode))completion;
- (void)loginWithEmail:(NSString *)email
              password:(NSString *)password
            completion:(void (^)(BOOL success, NSDictionary * _Nullable userRecord, NSString * _Nullable errorMessage, NSInteger statusCode))completion;

- (void)fetchCurrentUser:(void (^)(BOOL success, NSDictionary * _Nullable userRecord, NSString * _Nullable errorMessage, NSInteger statusCode))completion;

- (void)logout:(void (^)(BOOL success))completion;

- (void)changePasswordOld:(NSString *)oldPass
                      new:(NSString *)newPass
               completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;

// Device Registry
- (void)fetchDevices:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable devices, NSString * _Nullable errorMessage))completion;
- (void)lockDevice:(NSString *)deviceId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)unlockDevice:(NSString *)deviceId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)deleteDevice:(NSString *)deviceId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;

// User Management (Admin)
- (void)fetchUsers:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable users, NSString * _Nullable errorMessage))completion;
- (void)createUser:(NSDictionary *)userDict completion:(void (^)(BOOL success, NSDictionary * _Nullable createdUser, NSString * _Nullable errorMessage))completion;
- (void)updateUser:(NSString *)userId data:(NSDictionary *)userDict completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)deleteUser:(NSString *)userId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)importUsersCsv:(NSString *)csvContent completion:(void (^)(BOOL success, NSDictionary * _Nullable summary, NSString * _Nullable errorMessage))completion;

// Academic Classes & Sections
- (void)fetchClasses:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable classes, NSString * _Nullable errorMessage))completion;
- (void)getClassStudents:(NSString *)classId completion:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable students, NSString * _Nullable errorMessage))completion;
- (void)createClass:(NSDictionary *)classDict completion:(void (^)(BOOL success, NSDictionary * _Nullable createdClass, NSString * _Nullable errorMessage))completion;
- (void)updateClass:(NSString *)classId data:(NSDictionary *)classDict completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)deleteClass:(NSString *)classId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;

// Monitoring Sessions
- (void)fetchSessions:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable sessions, NSString * _Nullable errorMessage))completion;
- (void)startSessionWithClassId:(NSString *)classId
                          title:(NSString *)title
                         policy:(NSDictionary * _Nullable)policy
                     completion:(void (^)(BOOL success, NSDictionary * _Nullable sessionInfo, NSString * _Nullable errorMessage))completion;
- (void)endSession:(NSString *)sessionId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)configureActiveTiming:(NSDictionary *)timingData completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;

// Audit Events
- (void)fetchAuditLogs:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable logs, NSString * _Nullable errorMessage))completion;

// Student API
- (void)fetchStudentActiveSession:(void (^)(BOOL success, NSDictionary * _Nullable sessionInfo, NSString * _Nullable errorMessage))completion;
- (void)setStudentHandRaised:(BOOL)raised completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;

// Remote Controls & Broadcast
- (void)remoteBroadcastWithTitle:(NSString *)title
                         content:(NSString *)content
                      completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)remoteLockAll:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)remoteUnlockAll:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)remoteSendMessage:(NSString *)message target:(NSString *)target completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)remoteOpenUrl:(NSString *)url target:(NSString *)target completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)remotePowerAction:(NSString *)action target:(NSString *)target completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)remoteEnforceRules:(NSDictionary *)rules completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
// Remote Takeover: per-device input (POST /api/v1/devices/:id/input).
- (void)sendRemoteInput:(NSString *)deviceId payload:(NSDictionary *)payload completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
// Convenience wrappers forwarding to sendRemoteInput:payload:.
- (void)sendRemoteScroll:(NSString *)deviceId payload:(NSDictionary *)payload completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;
- (void)sendRemoteText:(NSString *)deviceId payload:(NSDictionary *)payload completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion;

@end

NS_ASSUME_NONNULL_END
#endif
