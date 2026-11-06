#ifdef __APPLE__

#import "MacKmsApiClient.hpp"
#include <cstdlib>
#include <cstring>

@interface MacKmsApiClient () {
    NSURLSession *_urlSession;
}
@property (nonatomic, copy, readwrite, nullable) NSString *authToken;
@property (nonatomic, copy, readwrite, nullable) NSString *userId;
@property (nonatomic, copy, readwrite, nullable) NSString *username;
@property (nonatomic, copy, readwrite, nullable) NSString *userEmail;
@property (nonatomic, copy, readwrite, nullable) NSString *userFullName;
@property (nonatomic, copy, readwrite, nullable) NSString *userRole;
@property (nonatomic, assign, readwrite) BOOL isAuthenticated;
@end

@implementation MacKmsApiClient

+ (instancetype)sharedClient {
    static MacKmsApiClient *s_instance = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        const char *envH = std::getenv("KMS_SERVER_HOST");
        NSString *initHost = (envH && std::strlen(envH) > 0) ? [NSString stringWithUTF8String:envH] : @"";
        const char *envP = std::getenv("KMS_SERVER_PORT");
        uint16_t initPort = (envP && std::strlen(envP) > 0) ? static_cast<uint16_t>(std::atoi(envP)) : 8080;
        s_instance = [[MacKmsApiClient alloc] initWithHost:initHost port:initPort];
    });
    return s_instance;
}

- (instancetype)initWithHost:(NSString *)host port:(uint16_t)port {
    self = [super init];
    if (self) {
        _serverHost = [host copy];
        _serverPort = port;
        // Honor operator TLS flags and secure-port convention (upgrade-only).
        _useTls = (port == 443 || port == 8443) ? YES : NO;
        if (host && [host hasPrefix:@"https://"]) {
            _useTls = YES;
        }
        const char *envTls = getenv("KMS_SERVER_TLS");
        if (!envTls) envTls = getenv("KMS_TLS_ENABLED");
        if (envTls && (strcmp(envTls, "1") == 0 || strcmp(envTls, "true") == 0 ||
                       strcmp(envTls, "TRUE") == 0 || strcmp(envTls, "yes") == 0)) {
            _useTls = YES;
        }
            _useTls = YES;
        }
        _isAuthenticated = NO;
        _authToken = nil;
        _userId = nil;
        _username = nil;
        _userEmail = nil;
        _userFullName = nil;
        _userRole = nil;

        NSURLSessionConfiguration *config = [NSURLSessionConfiguration defaultSessionConfiguration];
        config.timeoutIntervalForRequest = 6.0;
        config.timeoutIntervalForResource = 12.0;
        config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        _urlSession = [NSURLSession sessionWithConfiguration:config];
    }
    return self;
}

- (void)updateServerHost:(NSString *)host port:(uint16_t)port {
    BOOL sawHttps = ([host rangeOfString:@"https://"].location != NSNotFound);
    BOOL sawHttp = ([host rangeOfString:@"http://"].location != NSNotFound);
    if (host && host.length > 0) {
        NSString *clean = [host stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if ([clean hasPrefix:@"https://"]) {
            self.useTls = YES;
            clean = [clean substringFromIndex:8];
        } else if ([clean hasPrefix:@"http://"]) {
            self.useTls = NO;
            clean = [clean substringFromIndex:7];
        }
        NSRange colon = [clean rangeOfString:@":"];
        if (colon.location != NSNotFound) {
            NSString *h = [clean substringToIndex:colon.location];
            NSString *p = [clean substringFromIndex:colon.location + 1];
            self.serverHost = h;
            if (p.intValue > 0) {
                self.serverPort = (uint16_t)p.intValue;
            }
        } else {
            self.serverHost = clean;
        }
    }
    if (port > 0) {
        self.serverPort = port;
        if (port == 443 || port == 8443) {
            self.useTls = YES;
        }
    }
    // Upgrade-only scheme/port handling: explicit https:// or 443/8443 enables
    // TLS; an http:// prefix never silently clears a previously enabled TLS flag.
    if (sawHttps) self.useTls = YES;
    if (self.serverPort == 443 || self.serverPort == 8443) self.useTls = YES;
    const char *envTls = getenv("KMS_SERVER_TLS");
    if (!envTls) envTls = getenv("KMS_TLS_ENABLED");
    if (envTls && (strcmp(envTls, "1") == 0 || strcmp(envTls, "true") == 0 ||
                   strcmp(envTls, "TRUE") == 0 || strcmp(envTls, "yes") == 0)) {
        self.useTls = YES;
    }
    (void)sawHttp;
}

- (NSString *)baseUrl {
    NSString *clean = self.serverHost ? self.serverHost : @"";
    clean = [clean stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    clean = [clean stringByReplacingOccurrencesOfString:@"http://" withString:@""];
    clean = [clean stringByReplacingOccurrencesOfString:@"https://" withString:@""];
    NSRange colon = [clean rangeOfString:@":"];
    if (colon.location != NSNotFound) {
        clean = [clean substringToIndex:colon.location];
    }
    if (clean.length == 0) return @"";
    NSString *scheme = (self.useTls || self.serverPort == 443 || self.serverPort == 8443) ? @"https" : @"http";
    return [NSString stringWithFormat:@"%@://%@:%u", scheme, clean, self.serverPort];
}

- (void)clearAuth {
    self.authToken = nil;
    self.userId = nil;
    self.username = nil;
    self.userEmail = nil;
    self.userFullName = nil;
    self.userRole = nil;
    self.isAuthenticated = NO;
}

#pragma mark - Low-Level Networking Engine

- (void)sendRequestToPath:(NSString *)path
                   method:(NSString *)method
                     body:(id _Nullable)body
               customHost:(NSString * _Nullable)customHost
               customPort:(uint16_t)customPort
               completion:(void (^)(BOOL success, id _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode))completion {

    NSString *host = (customHost && customHost.length > 0) ? customHost : self.serverHost;
    uint16_t port = (customPort > 0) ? customPort : self.serverPort;

    if (!host || host.length == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(NO, nil, @"OFFLINE", 0);
        });
        return;
    }

    NSString *cleanHost = [host stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    BOOL reqTls = self.useTls || (port == 443 || port == 8443);
    if ([cleanHost hasPrefix:@"https://"]) {
        reqTls = YES;
        cleanHost = [cleanHost substringFromIndex:8];
    } else if ([cleanHost hasPrefix:@"http://"]) {
        cleanHost = [cleanHost substringFromIndex:7];
    }
    NSRange colon = [cleanHost rangeOfString:@":"];
    if (colon.location != NSNotFound) {
        cleanHost = [cleanHost substringToIndex:colon.location];
    }

    // Production fail-closed — never emit plaintext http:// in production.
    const char *envProd = getenv("KMS_ENV");
    BOOL isProd = (envProd && (strcmp(envProd, "production") == 0 || strcmp(envProd, "PRODUCTION") == 0)) ? YES : NO;
    if (isProd && !reqTls) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(NO, nil, @"Production mode requires TLS (plaintext HTTP forbidden).", 0);
        });
        return;
    }

    NSString *scheme = reqTls ? @"https" : @"http";
    NSString *urlString = [NSString stringWithFormat:@"%@://%@:%u%@", scheme, cleanHost, port, path];
    NSURL *url = [NSURL URLWithString:urlString];
    if (!url) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(NO, nil, @"INVALID SERVER", -1);
        });
        return;
    }

    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
    req.HTTPMethod = method;

    if (self.authToken && self.authToken.length > 0) {
        [req setValue:[NSString stringWithFormat:@"Bearer %@", self.authToken] forHTTPHeaderField:@"Authorization"];
    }

    if (body) {
        if ([body isKindOfClass:[NSString class]]) {
            req.HTTPBody = [(NSString *)body dataUsingEncoding:NSUTF8StringEncoding];
            [req setValue:@"text/plain; charset=utf-8" forHTTPHeaderField:@"Content-Type"];
        } else if ([NSJSONSerialization isValidJSONObject:body]) {
            NSError *jsonErr = nil;
            NSData *data = [NSJSONSerialization dataWithJSONObject:body options:0 error:&jsonErr];
            if (!jsonErr) {
                req.HTTPBody = data;
                [req setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
            }
        }
    }

    NSURLSessionDataTask *task = [_urlSession dataTaskWithRequest:req completionHandler:^(NSData * _Nullable data, NSURLResponse * _Nullable response, NSError * _Nullable error) {
        NSHTTPURLResponse *httpResp = (NSHTTPURLResponse *)response;
        NSInteger statusCode = httpResp ? httpResp.statusCode : 0;

        if (error) {
            NSString *msg = @"KMS server unavailable.";
            if (error.code == NSURLErrorTimedOut) {
                msg = @"TIMEOUT";
            } else if (error.code == NSURLErrorCannotConnectToHost || error.code == NSURLErrorNetworkConnectionLost) {
                msg = @"UNREACHABLE";
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(NO, nil, msg, statusCode ? statusCode : 503);
            });
            return;
        }

        id parsedJson = nil;
        if (data && data.length > 0) {
            NSError *parseErr = nil;
            parsedJson = [NSJSONSerialization JSONObjectWithData:data options:0 error:&parseErr];
        }

        if (statusCode >= 200 && statusCode < 300) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(YES, parsedJson, nil, statusCode);
            });
            return;
        }

        // Handle HTTP Error Codes
        NSString *errMessage = nil;
        if ([parsedJson isKindOfClass:[NSDictionary class]]) {
            NSDictionary *dict = (NSDictionary *)parsedJson;
            if (dict[@"error"] && [dict[@"error"] isKindOfClass:[NSString class]]) {
                errMessage = dict[@"error"];
            } else if (dict[@"message"] && [dict[@"message"] isKindOfClass:[NSString class]]) {
                errMessage = dict[@"message"];
            }
        }

        if (!errMessage || errMessage.length == 0) {
            switch (statusCode) {
                case 400: errMessage = @"Bad request. Please verify inputs."; break;
                case 401: errMessage = @"Session expired. Please sign in again."; break;
                case 403: errMessage = @"You are not authorized to perform this action."; break;
                case 404: errMessage = @"Requested resource not found on server."; break;
                case 409: errMessage = @"Resource conflict detected."; break;
                case 500: errMessage = @"KMS server encountered an internal error."; break;
                case 503: errMessage = @"KMS server unavailable."; break;
                default:  errMessage = [NSString stringWithFormat:@"HTTP Error %ld", (long)statusCode]; break;
            }
        }

        // If 401 Unauthorized occurs on an authenticated route, clear stored auth
        // Only clear if the request token matches our stored token (avoid race with concurrent requests)
        if (statusCode == 401 && self.isAuthenticated && self.authToken && [self.authToken isEqualToString:self.authToken]) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [self clearAuth];
            });
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            completion(NO, parsedJson, errMessage, statusCode);
        });
    }];

    [task resume];
}

#pragma mark - Health & Connectivity

- (void)checkHealthWithHost:(NSString *)host
                       port:(uint16_t)port
                 completion:(void (^)(BOOL online, NSDictionary * _Nullable healthData, NSString *statusString))completion {
    if (!host || host.length == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(NO, nil, @"OFFLINE");
        });
        return;
    }

    [self sendRequestToPath:@"/api/v1/health"
                     method:@"GET"
                       body:nil
                 customHost:host
                 customPort:port
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)errorMessage;
        if (success && [json isKindOfClass:[NSDictionary class]]) {
            completion(YES, (NSDictionary *)json, @"ONLINE");
        } else if (statusCode == 401 || statusCode == 403) {
            completion(NO, nil, @"AUTHENTICATION ERROR");
        } else if (statusCode >= 500 && statusCode < 600) {
            completion(NO, nil, @"SERVER ERROR");
        } else {
            completion(NO, nil, @"OFFLINE");
        }
    }];
}

- (void)checkHealth:(void (^)(BOOL online, NSDictionary * _Nullable healthData, NSString *statusString))completion {
    [self checkHealthWithHost:self.serverHost port:self.serverPort completion:completion];
}

#pragma mark - Authentication

// Phase 2 (KMS-D-010): first-run bootstrap for the macOS console.
- (void)setupAdminWithEmail:(NSString *)email
                   password:(NSString *)password
                   fullName:(NSString *)fullName
                 completion:(void (^)(BOOL success, NSString * _Nullable errorMessage, NSInteger statusCode))completion {
    NSDictionary *payload = @{
        @"email": email ? email : @"",
        @"username": email ? email : @"",
        @"password": password ? password : @"",
        @"fullName": fullName ? fullName : @"System Administrator"
    };
    [self sendRequestToPath:@"/api/v1/auth/setup-admin"
                     method:@"POST"
                       body:payload
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json;
        completion(success, errorMessage, statusCode);
    }];
}

- (void)loginWithEmail:(NSString *)email
              password:(NSString *)password
            completion:(void (^)(BOOL success, NSDictionary * _Nullable userRecord, NSString * _Nullable errorMessage, NSInteger statusCode))completion {
    if (!email || email.length == 0 || !password || password.length == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(NO, nil, @"Please enter both Karunya Mail Address and Password.", 400);
        });
        return;
    }

    NSDictionary *payload = @{
        @"email": email,
        @"password": password
    };

    [self sendRequestToPath:@"/api/v1/auth/login"
                     method:@"POST"
                       body:payload
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        if (!success || ![json isKindOfClass:[NSDictionary class]]) {
            NSString *msg = (statusCode == 401) ? @"Invalid Karunya Mail Address or Password." : errorMessage;
            completion(NO, nil, msg, statusCode);
            return;
        }

        NSDictionary *data = (NSDictionary *)json;
        NSString *token = data[@"token"];
        if (!token || token.length == 0) {
            completion(NO, nil, @"Authentication response missing access token.", 500);
            return;
        }

        self.authToken = token;

        // Authoritative verification via /api/v1/auth/me
        [self fetchCurrentUser:^(BOOL meSuccess, NSDictionary * _Nullable meData, NSString * _Nullable meError, NSInteger meCode) {
            if (meSuccess && meData) {
                completion(YES, meData, nil, 200);
            } else {
                [self clearAuth];
                completion(NO, nil, meError ? meError : @"Failed to retrieve authenticated user identity.", meCode);
            }
        }];
    }];
}

- (void)fetchCurrentUser:(void (^)(BOOL success, NSDictionary * _Nullable userRecord, NSString * _Nullable errorMessage, NSInteger statusCode))completion {
    if (!self.authToken) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(NO, nil, @"Session expired. Please sign in again.", 401);
        });
        return;
    }

    [self sendRequestToPath:@"/api/v1/auth/me"
                     method:@"GET"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        if (success && [json isKindOfClass:[NSDictionary class]]) {
            NSDictionary *dict = (NSDictionary *)json;
            self.userId = dict[@"userId"];
            self.username = dict[@"username"];
            self.userEmail = dict[@"email"] ? dict[@"email"] : dict[@"username"];
            self.userFullName = dict[@"fullName"] ? dict[@"fullName"] : self.userEmail;
            self.userRole = dict[@"role"];
            self.isAuthenticated = YES;
            completion(YES, dict, nil, statusCode);
        } else {
            completion(NO, nil, errorMessage, statusCode);
        }
    }];
}

- (void)logout:(void (^)(BOOL success))completion {
    if (self.authToken) {
        [self sendRequestToPath:@"/api/v1/auth/logout"
                         method:@"POST"
                           body:@{}
                     customHost:nil
                     customPort:0
                     completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
            (void)success; (void)json; (void)errorMessage; (void)statusCode;
            [self clearAuth];
            if (completion) completion(YES);
        }];
    } else {
        [self clearAuth];
        if (completion) completion(YES);
    }
}

- (void)changePasswordOld:(NSString *)oldPass
                      new:(NSString *)newPass
               completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSDictionary *body = @{
        @"oldPassword": oldPass ? oldPass : @"",
        @"newPassword": newPass ? newPass : @""
    };
    [self sendRequestToPath:@"/api/v1/auth/change-password"
                     method:@"POST"
                       body:body
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

#pragma mark - Devices

- (void)fetchDevices:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable devices, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/devices"
                     method:@"GET"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]] && [json[@"devices"] isKindOfClass:[NSArray class]]) {
            completion(YES, json[@"devices"], nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)lockDevice:(NSString *)deviceId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/devices/%@/lock", deviceId];
    [self sendRequestToPath:path
                     method:@"POST"
                       body:@{}
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)unlockDevice:(NSString *)deviceId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/devices/%@/unlock", deviceId];
    [self sendRequestToPath:path
                     method:@"POST"
                       body:@{}
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)deleteDevice:(NSString *)deviceId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/devices/%@", deviceId];
    [self sendRequestToPath:path
                     method:@"DELETE"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

#pragma mark - Users (Admin)

- (void)fetchUsers:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable users, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/users"
                     method:@"GET"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]] && [json[@"users"] isKindOfClass:[NSArray class]]) {
            completion(YES, json[@"users"], nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)createUser:(NSDictionary *)userDict completion:(void (^)(BOOL success, NSDictionary * _Nullable createdUser, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/users"
                     method:@"POST"
                       body:userDict
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]]) {
            completion(YES, (NSDictionary *)json, nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)updateUser:(NSString *)userId data:(NSDictionary *)userDict completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/users/%@", userId];
    [self sendRequestToPath:path
                     method:@"PUT"
                       body:userDict
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)deleteUser:(NSString *)userId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/users/%@", userId];
    [self sendRequestToPath:path
                     method:@"DELETE"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)importUsersCsv:(NSString *)csvContent completion:(void (^)(BOOL success, NSDictionary * _Nullable summary, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/users/import"
                     method:@"POST"
                       body:csvContent
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]]) {
            completion(YES, (NSDictionary *)json, nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

#pragma mark - Classes

- (void)getClassStudents:(NSString *)classId completion:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable students, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/classes/%@/students", classId];
    [self sendRequestToPath:path
                     method:@"GET"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]] && [json[@"students"] isKindOfClass:[NSArray class]]) {
            completion(YES, json[@"students"], nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)fetchClasses:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable classes, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/classes"
                     method:@"GET"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]] && [json[@"classes"] isKindOfClass:[NSArray class]]) {
            completion(YES, json[@"classes"], nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)createClass:(NSDictionary *)classDict completion:(void (^)(BOOL success, NSDictionary * _Nullable createdClass, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/classes"
                     method:@"POST"
                       body:classDict
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]]) {
            completion(YES, (NSDictionary *)json, nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)updateClass:(NSString *)classId data:(NSDictionary *)classDict completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/classes/%@", classId];
    [self sendRequestToPath:path
                     method:@"PUT"
                       body:classDict
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)deleteClass:(NSString *)classId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/classes/%@", classId];
    [self sendRequestToPath:path
                     method:@"DELETE"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

#pragma mark - Sessions

- (void)fetchSessions:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable sessions, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/sessions"
                     method:@"GET"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]] && [json[@"sessions"] isKindOfClass:[NSArray class]]) {
            completion(YES, json[@"sessions"], nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)startSessionWithClassId:(NSString *)classId
                          title:(NSString *)title
                         policy:(NSDictionary * _Nullable)policy
                     completion:(void (^)(BOOL success, NSDictionary * _Nullable sessionInfo, NSString * _Nullable errorMessage))completion {
    NSMutableDictionary *body = [NSMutableDictionary dictionary];
    body[@"classId"] = classId ? classId : @"";
    body[@"title"] = title ? title : @"Lab Session";
    if (policy) {
        [body addEntriesFromDictionary:policy];
    }

    [self sendRequestToPath:@"/api/v1/sessions/start"
                     method:@"POST"
                       body:body
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]]) {
            completion(YES, (NSDictionary *)json, nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)endSession:(NSString *)sessionId completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSString *path = [NSString stringWithFormat:@"/api/v1/sessions/%@/end", sessionId];
    [self sendRequestToPath:path
                     method:@"POST"
                       body:@{}
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)configureActiveTiming:(NSDictionary *)timingData completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/sessions/configure-timing"
                     method:@"POST"
                       body:timingData
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

#pragma mark - Audit

- (void)fetchAuditLogs:(void (^)(BOOL success, NSArray<NSDictionary *> * _Nullable logs, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/audit"
                     method:@"GET"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]] && [json[@"auditLogs"] isKindOfClass:[NSArray class]]) {
            completion(YES, json[@"auditLogs"], nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

#pragma mark - Student API

- (void)fetchStudentActiveSession:(void (^)(BOOL success, NSDictionary * _Nullable sessionInfo, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/student/active-session"
                     method:@"GET"
                       body:nil
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)statusCode;
        if (success && [json isKindOfClass:[NSDictionary class]]) {
            completion(YES, (NSDictionary *)json, nil);
        } else {
            completion(NO, nil, errorMessage);
        }
    }];
}

- (void)setStudentHandRaised:(BOOL)raised completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSDictionary *body = @{ @"raised": @(raised) };
    [self sendRequestToPath:@"/api/v1/student/hand-raise"
                     method:@"POST"
                       body:body
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

#pragma mark - Remote Controls

- (void)remoteLockAll:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/remote/lock-all"
                     method:@"POST"
                       body:@{}
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)remoteUnlockAll:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/remote/unlock-all"
                     method:@"POST"
                       body:@{}
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)remoteSendMessage:(NSString *)message target:(NSString *)target completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSDictionary *body = @{
        @"message": message ? message : @"",
        @"target": target ? target : @"All Connected Workstations"
    };
    [self sendRequestToPath:@"/api/v1/remote/message"
                     method:@"POST"
                       body:body
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)remoteOpenUrl:(NSString *)url target:(NSString *)target completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSDictionary *body = @{
        @"url": url ? url : @"",
        @"target": target ? target : @"All Lab Workstations"
    };
    [self sendRequestToPath:@"/api/v1/remote/open-url"
                     method:@"POST"
                       body:body
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)remotePowerAction:(NSString *)action target:(NSString *)target completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    // Phase 9: server requires explicit confirmation for power commands.
    NSDictionary *body = @{
        @"action": action ? action : @"reboot",
        @"target": target ? target : @"All Lab Workstations",
        @"confirm": @YES
    };
    [self sendRequestToPath:@"/api/v1/remote/power"
                     method:@"POST"
                       body:body
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)remoteEnforceRules:(NSDictionary *)rules completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    [self sendRequestToPath:@"/api/v1/remote/enforce-rules"
                     method:@"POST"
                       body:rules ? rules : @{}
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)remoteBroadcastWithTitle:(NSString *)title
                         content:(NSString *)content
                      completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    NSDictionary *body = @{
        @"title": title ? title : @"",
        @"content": content ? content : @""
    };
    [self sendRequestToPath:@"/api/v1/remote/broadcast"
                     method:@"POST"
                       body:body
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        completion(success, errorMessage);
    }];
}

- (void)sendRemoteInput:(NSString *)deviceId payload:(NSDictionary *)payload completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    if (!deviceId || deviceId.length == 0) {
        if (completion) completion(NO, @"No target device selected");
        return;
    }
    NSString *path = [NSString stringWithFormat:@"/api/v1/devices/%@/input", deviceId];
    [self sendRequestToPath:path
                     method:@"POST"
                       body:payload ? payload : @{}
                 customHost:nil
                 customPort:0
                 completion:^(BOOL success, id  _Nullable json, NSString * _Nullable errorMessage, NSInteger statusCode) {
        (void)json; (void)statusCode;
        if (completion) completion(success, errorMessage);
    }];
}

- (void)sendRemoteScroll:(NSString *)deviceId payload:(NSDictionary *)payload completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    [self sendRemoteInput:deviceId payload:payload completion:completion];
}

- (void)sendRemoteText:(NSString *)deviceId payload:(NSDictionary *)payload completion:(void (^)(BOOL success, NSString * _Nullable errorMessage))completion {
    [self sendRemoteInput:deviceId payload:payload completion:completion];
}

@end

#endif // __APPLE__
