#include <stdio.h>

static int helper(int a) {
    if (a > 0) {
        return a * 2;
    }
    return 0;
}

int main(void) {
    int values[3] = {1, 2, 3};
    for (int i = 0; i < 3; i++) {
        printf("%d\n", helper(values[i]));
    }
    return 0;
}
