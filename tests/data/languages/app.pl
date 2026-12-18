#!/usr/bin/perl
# Counts the words of the files it is given.
use strict;
use warnings;

package Counter;

sub new {
    my ($class, %args) = @_;
    my $self = { total => 0, words => {}, name => $args{name} // "counter" };
    return bless $self, $class;
}

sub add {
    my ($self, $line) = @_;
    foreach my $word (split /\s+/, $line) {
        next unless length $word;
        $self->{words}{lc $word}++;
        $self->{total} += 1;
    }
    return $self;
}

sub report {
    my $self = shift;
    my @top = sort { $self->{words}{$b} <=> $self->{words}{$a} } keys %{ $self->{words} };
    printf "%-10s %d\n", $_, $self->{words}{$_} for @top[0 .. 2];
    print "total: $self->{total}\n";
}

package main;

my $counter = Counter->new(name => 'files');
while (my $line = <STDIN>) {
    chomp $line;
    $line =~ s/[[:punct:]]//g;
    $counter->add($line) if $line =~ m/\w/;
}
$counter->report;

print <<"END";
Done with @ARGV.
END

=pod

=head1 NAME

app.pl - counts words

=cut

__END__
Nothing is read below this line.
