package m

import "testing"

func TestAdd(t *testing.T) {
	if 1+1 != 2 {
		t.Fatal("no")
	}
}

func TestSub(t *testing.T) {
	t.Errorf("got %d, want %d", 1, 2)
}

func TestLater(t *testing.T) {
	t.Skip("not yet")
}

func TestDouble(t *testing.T) {
	if Double(2) != 4 {
		t.Fatal("no")
	}
}
