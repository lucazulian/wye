#import <Foundation/Foundation.h>
// A greeter.
@interface Greeter : NSObject
@property (nonatomic, copy) NSString *name;
- (void)greet:(NSString *)who times:(int)n;
@end

@implementation Greeter
- (void)greet:(NSString *)who times:(int)n {
    for (int i = 0; i < n; i++) {
        NSLog(@"Hello %@", who);
    }
}
@end

int main(void) {
    return 0;
}
